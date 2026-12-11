"""PoC-3, question 2: how often does the stall policy make the forwarder
reconnect to the local broker, and what does a reconnect cost?

The forwarder is modelled as designed (architecture, section 11.3), on
paho driven like libmosquitto's external loop: its own select(), with
loop_read(1), loop_write() and loop_misc(). It has `slots` places for
QoS 1 messages that the cloud hasn't acknowledged. When they are full it
stops reading; after `disconnect_after` it disconnects and keeps its
session; when a slot frees up it reads again or reconnects.

The cloud is simulated, because only the local side is measured here: it
acknowledges each QoS 1 message after a latency, at most at a rate, and
not at all during its scripted stalls. QoS 0 goes to the cloud when the
forwarder has a free slot, and is dropped otherwise (FWD-16).

    scripts/podman.sh python3 poc/forwarding/churn_check.py [SCENARIO ...]
"""

from __future__ import annotations

import select
import statistics
import sys
import tempfile
import threading
import time
from dataclasses import dataclass, field

import paho.mqtt.client as mqtt
from paho.mqtt.packettypes import PacketTypes
from paho.mqtt.properties import Properties

from stall_check import FILTER, FWD_ID, Broker

QUIET_S = 2.0


@dataclass
class Scenario:
    name: str
    what: str
    stalls: list[tuple[float, float]] = field(default_factory=list)  # (start, length) in s
    rate1: int = 200                    # QoS 1 published per second
    rate0: int = 200                    # QoS 0 published per second
    duration: float = 20.0              # s of publishing
    ack_ms: float = 20.0                # the cloud's PUBACK latency
    ack_rate: float = 0.0               # the cloud's acknowledgements per second; 0: no limit
    disconnect_after: float = 1.0       # s
    slots: int = 8
    transport: str = "unix"
    broker: dict = field(default_factory=dict)


def every(period: float, length: float, start: float = 2.0, end: float = 20.0) -> list[tuple[float, float]]:
    out, t = [], start
    while t < end:
        out.append((t, length))
        t += period
    return out


SCENARIOS = [
    Scenario("steady", "no stalls"),
    Scenario("short", "0.3 s stalls every 2 s, below the threshold", every(2.0, 0.3)),
    Scenario("near", "1.2 s stalls every 3 s, just over the threshold", every(3.0, 1.2)),
    Scenario("near-tcp", "as near, over TCP loopback", every(3.0, 1.2), transport="tcp"),
    Scenario("flapping", "1.2 s stalls every 1.5 s: the worst case", every(1.5, 1.2)),
    Scenario("flapping-3s", "as flapping, threshold 3 s", every(1.5, 1.2), disconnect_after=3.0),
    Scenario("long", "one 10 s stall", [(5.0, 10.0)]),
    Scenario("slow-cloud", "no stalls, the cloud acknowledges 150/s for 200/s published", ack_rate=150),
    Scenario("slow-cloud-latency", "the cloud's PUBACK takes 300 ms: 8 slots carry 27/s", ack_ms=300),
    Scenario("slow-cloud-latency-noqos0", "as slow-cloud-latency without QoS 0", ack_ms=300, rate0=0),
    Scenario("slow-cloud-latency-32", "as slow-cloud-latency with 32 slots", ack_ms=300, slots=32),
]


class Cloud:
    def __init__(self, s: Scenario, t0: float):
        self.s, self.t0 = s, t0
        self.tokens, self.last = 1.0, t0

    def up(self, now: float) -> bool:
        t = now - self.t0
        return not any(a <= t < a + n for a, n in self.s.stalls)

    def acks(self, now: float, sent: list[float]) -> int:
        """How many of the oldest in-flight messages are acknowledged now."""
        if not self.up(now):
            return 0
        due = sum(1 for t in sent if now - t >= self.s.ack_ms / 1000)
        if self.s.ack_rate:
            self.tokens = min(self.tokens + (now - self.last) * self.s.ack_rate, self.s.ack_rate / 10)
            self.last = now
            due = min(due, int(self.tokens))
            self.tokens -= due
        return due


class Forwarder:
    def __init__(self, s: Scenario, broker: Broker):
        self.s, self.broker = s, broker
        self.sent: list[float] = []                 # local receipt time of each slot's message
        self.q1: list[int] = []
        self.q1_pub: dict[int, float] = {}
        self.latency: list[float] = []              # publish to the cloud's PUBACK, s
        self.q0_fwd = self.q0_drop = 0
        self.overflow = 0                           # QoS 1 read with no free slot
        self.reconnects = self.pauses = 0
        self.connect_ms: list[float] = []
        self.state = "reading"
        self.paused_at = 0.0
        self.last_rx = time.monotonic()
        self.c = self._connect(first=True)

    def _connect(self, first: bool = False) -> mqtt.Client:
        c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=FWD_ID, protocol=mqtt.MQTTv5,
                        transport=self.s.transport)
        c.on_message = self._message
        done = {}
        c.on_connect = lambda cl, ud, flags, rc, p: done.update(present=flags.session_present)
        props = Properties(PacketTypes.CONNECT)
        props.SessionExpiryInterval = 7 * 24 * 3600
        host = self.broker.unix if self.s.transport == "unix" else "127.0.0.1"
        t = time.monotonic()
        c.connect(host, self.broker.port, 60, clean_start=False, properties=props)
        while "present" not in done:
            c.loop(0.01)
        self.connect_ms.append((time.monotonic() - t) * 1000)
        if first or not done["present"]:
            c.subscribe(FILTER, qos=1)
            c.loop(0.05)
        return c

    def _message(self, cl, ud, msg) -> None:
        now = time.monotonic()
        self.last_rx = now
        kind, seq, pub_t = msg.payload.decode().split(":")[:3]
        free = self.s.slots - len(self.sent)
        if kind == "q0":
            if free > 0:
                self.q0_fwd += 1
            else:
                self.q0_drop += 1
            return
        seq = int(seq)
        self.q1.append(seq)
        self.q1_pub[seq] = float(pub_t)
        if free <= 0:
            self.overflow += 1
        self.sent.append(now)
        self.pending.append(seq)

    pending: list[int] = []

    def step(self, cloud: Cloud) -> None:
        now = time.monotonic()
        n = cloud.acks(now, self.sent)
        for _ in range(n):
            self.sent.pop(0)
            seq = self.pending.pop(0)
            self.latency.append(now - self.q1_pub[seq])
        free = self.s.slots - len(self.sent)

        if self.state == "reading" and free <= 0:
            self.state, self.paused_at = "paused", now
            self.pauses += 1
        elif self.state == "paused":
            if free > 0:
                self.state = "reading"
            elif now - self.paused_at >= self.s.disconnect_after:
                self.c.disconnect()
                self.c.loop_write()
                self.state = "disconnected"
        elif self.state == "disconnected" and free > 0:
            self.c = self._connect()
            self.reconnects += 1
            self.state = "reading"

        if self.state == "disconnected":
            time.sleep(0.002)
            return
        sock = self.c.socket()
        rd = [sock] if self.state == "reading" else []
        wr = [sock] if self.c.want_write() else []
        r, w, _ = select.select(rd, wr, [], 0.002)
        if r:
            self.c.loop_read(1)
        if w:
            self.c.loop_write()
        self.c.loop_misc()


def publisher(port: int, s: Scenario, stop: threading.Event) -> None:
    pub = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="churn-pub", protocol=mqtt.MQTTv5)
    pub.max_inflight_messages_set(1000)
    pub.connect("127.0.0.1", port)
    pub.loop_start()
    t0 = time.monotonic()
    i1 = i0 = 0
    while time.monotonic() - t0 < s.duration:
        t = time.monotonic() - t0
        while i1 < t * s.rate1:
            pub.publish(f"cloud/out/q1/{i1 % 8}", f"q1:{i1}:{time.monotonic()}:".encode(), qos=1)
            i1 += 1
        while i0 < t * s.rate0:
            pub.publish(f"cloud/out/q0/{i0 % 8}", f"q0:{i0}:{time.monotonic()}:".encode(), qos=0)
            i0 += 1
        time.sleep(0.002)
    time.sleep(0.5)
    pub.loop_stop()
    pub.disconnect()
    stop.published = (i1, i0)
    stop.set()


def pct(xs: list[float], p: float) -> float:
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(p * len(xs)))] if xs else 0.0


def run(s: Scenario) -> dict:
    with tempfile.TemporaryDirectory(prefix="churn-") as work:
        broker = Broker(work, s.broker)
        broker.start()
        try:
            fwd = Forwarder(s, broker)
            fwd.pending = []
            done = threading.Event()
            th = threading.Thread(target=publisher, args=(broker.port, s, done))
            t0 = time.monotonic()
            cloud = Cloud(s, t0)
            th.start()
            while not done.is_set() or fwd.sent or time.monotonic() - fwd.last_rx < QUIET_S:
                fwd.step(cloud)
                if time.monotonic() - t0 > s.duration + 120:
                    break
            th.join()
            if fwd.state != "disconnected":
                fwd.c.disconnect()
        finally:
            broker.stop()
    n1, n0 = done.published
    got = set(fwd.q1)
    return {
        "qos1": f"{len(got)}/{n1}",
        "qos1_lost": n1 - len(got),
        "qos1_twice": len(fwd.q1) - len(got),
        "qos1_in_order": all(a < b for a, b in zip(fwd.q1, fwd.q1[1:])),
        "qos0_forwarded": f"{fwd.q0_fwd}/{n0}",
        "qos0_dropped_fwd": fwd.q0_drop,
        "pauses": fwd.pauses,
        "reconnects": fwd.reconnects,
        "reconnects_per_min": round(fwd.reconnects / s.duration * 60, 1),
        "connect_ms_avg_max": (f"{statistics.mean(fwd.connect_ms[1:]):.1f} / {max(fwd.connect_ms[1:]):.1f}"
                               if len(fwd.connect_ms) > 1 else "-"),
        "latency_s_p50_p99_max": f"{pct(fwd.latency, .5):.2f} / {pct(fwd.latency, .99):.2f} / "
                                 f"{max(fwd.latency, default=0):.2f}",
        "overflow": fwd.overflow,
        "drain_s": round(time.monotonic() - t0 - s.duration, 1),
    }


def main(names: list[str]) -> int:
    chosen = [s for s in SCENARIOS if not names or s.name in names]
    if not chosen:
        print("scenarios:", ", ".join(s.name for s in SCENARIOS))
        return 2
    for s in chosen:
        print(f"\n== {s.name}: {s.what}")
        print(f"   {s.transport}, {s.rate1}/s QoS 1 and {s.rate0}/s QoS 0 for {s.duration:g} s, "
              f"slots {s.slots}, disconnect after {s.disconnect_after:g} s, ack {s.ack_ms:g} ms"
              + (f", ack rate {s.ack_rate:g}/s" if s.ack_rate else ""))
        try:
            r = run(s)
        except Exception as e:
            print(f"   FAILED: {e!r}")
            continue
        for k, v in r.items():
            print(f"   {k:24} {v}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
