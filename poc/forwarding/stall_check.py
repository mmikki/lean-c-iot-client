"""PoC-3, question 1: does Mosquitto keep QoS 1 messages for the
forwarder's persistent session through a stall?

Runs a real Mosquitto with each scenario's settings. A paho client plays
the forwarder: MQTT 5, a fixed client ID, no clean start, a long session
expiry, subscribed to cloud/out/# with QoS 1. Like libmosquitto, paho
acknowledges a message as soon as it has read it, so the forwarder's
stall modes are:

- read:       it doesn't call the client's loop, so nothing is read;
- disconnect: it disconnects cleanly and keeps its session;
- drop:       it closes the socket without a word, as a crash would;
- noack:      it keeps reading but acknowledges no QoS 1 message, with
              Receive Maximum 16, as our own local leg does while the
              cloud is away (architecture, section 11.3). paho's
              manual_ack holds the PUBACKs back.

During the stall a publisher sends QoS 1 and QoS 0 messages, interleaved.
Then the forwarder resumes, reads until the broker goes quiet, and the
script reports what arrived, what was sent twice or out of order, and the
broker's own drop counter.

    scripts/podman.sh python3 poc/forwarding/stall_check.py [SCENARIO ...]
"""

from __future__ import annotations

import os
import signal
import socket
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field

import paho.mqtt.client as mqtt
from paho.mqtt.packettypes import PacketTypes
from paho.mqtt.properties import Properties

MOSQUITTO = "mosquitto-test" if os.path.exists("/usr/local/bin/mosquitto-test") else "mosquitto"
FWD_ID = "iotc-forwarder"
FILTER = "cloud/out/#"
QUIET_S = 2.0               # the broker is drained after this long with nothing new


@dataclass
class Scenario:
    name: str
    what: str
    mode: str                           # read, disconnect, drop or noack
    qos1: int                           # QoS 1 messages published in the stall
    qos0: int                           # QoS 0 messages, interleaved
    payload: int = 100                  # bytes each
    broker: dict = field(default_factory=dict)  # mosquitto.conf settings
    keep_alive: int = 60
    stall_s: float = 0.0                # extra time stalled after publishing
    restart: bool = False               # restart the broker during the stall
    crash: bool = False                 # ... killed with SIGKILL, not stopped


SCENARIOS = [
    Scenario("read-defaults", "not reading, Mosquitto's defaults", "read", 500, 500),
    Scenario("read-queue-full", "not reading, more QoS 1 than max_queued_messages", "read", 500, 0,
             broker={"max_queued_messages": 100}),
    Scenario("read-qos0-crowding", "not reading, QoS 0 beside QoS 1 with a small queue", "read", 50, 500,
             broker={"max_queued_messages": 100}),
    Scenario("read-bytes", "not reading, max_queued_bytes the limit", "read", 500, 0, payload=1000,
             broker={"max_queued_messages": 0, "max_queued_bytes": 100_000}),
    Scenario("read-big", "not reading, 4 MB of QoS 1, past the kernel's socket buffers", "read", 400, 0,
             payload=10_000, broker={"max_queued_messages": 1000}),
    Scenario("read-keepalive", "not reading for longer than 1.5 x keep-alive", "read", 50, 50,
             keep_alive=5, stall_s=10),
    Scenario("disc-defaults", "disconnected with the session kept, defaults", "disconnect", 500, 500),
    Scenario("disc-queue-qos0", "disconnected, queue_qos0_messages true, small queue", "disconnect", 50, 500,
             broker={"max_queued_messages": 100, "queue_qos0_messages": "true"}),
    Scenario("disc-restart", "disconnected, broker restarted, persistence on", "disconnect", 500, 500,
             broker={"persistence": "true"}, restart=True),
    Scenario("disc-restart-nopersist", "disconnected, broker restarted, persistence off", "disconnect", 500, 0,
             restart=True),
    Scenario("drop-big", "not reading, then the socket closed without a word", "drop", 400, 0,
             payload=10_000, broker={"max_queued_messages": 1000}),
    Scenario("disc-crash", "disconnected, broker killed, persistence on, default autosave", "disconnect", 500, 0,
             broker={"persistence": "true"}, restart=True, crash=True),
    Scenario("disc-crash-autosave", "disconnected, broker killed, persistence on, autosave every change", "disconnect",
             500, 0, broker={"persistence": "true", "autosave_interval": 1, "autosave_on_changes": "true"},
             restart=True, crash=True, stall_s=2),
    Scenario("disc-queue-full", "disconnected, more QoS 1 than max_queued_messages", "disconnect", 500, 0,
             broker={"max_queued_messages": 100}),
    Scenario("read-qos0-flood", "not reading, 20 MB of QoS 0: does the broker hold it all?", "read", 0, 2000,
             payload=10_000),
    Scenario("read-qos0-flood-mixed", "not reading, 20 MB of QoS 0 beside 50 QoS 1, small queue", "read", 50, 2000,
             payload=10_000, broker={"max_queued_messages": 100}),
    # Our own local leg: reading on, QoS 1 held back by Receive Maximum.
    Scenario("noack-defaults", "reading, no QoS 1 acknowledged, Mosquitto's defaults", "noack", 500, 500),
    Scenario("noack-queue-full", "reading, no QoS 1 acknowledged, more than max_queued_messages", "noack",
             500, 0, broker={"max_queued_messages": 100}),
    Scenario("noack-qos0-crowding", "reading, no QoS 1 acknowledged, QoS 0 beside QoS 1, small queue", "noack",
             50, 500, broker={"max_queued_messages": 100}),
    Scenario("noack-qos0-flood-mixed", "reading, no QoS 1 acknowledged, 20 MB of QoS 0 beside 50 QoS 1, "
             "small queue", "noack", 50, 2000, payload=10_000, broker={"max_queued_messages": 100}),
    Scenario("noack-qos0-flood-2k", "reading, no QoS 1 acknowledged, 2 KB QoS 0 (the client's largest) beside "
             "50 QoS 1, small queue", "noack", 50, 2000, payload=2000, broker={"max_queued_messages": 100}),
    Scenario("noack-keepalive", "reading, no QoS 1 acknowledged for longer than 1.5 x keep-alive", "noack",
             50, 50, keep_alive=5, stall_s=10),
]


def free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Broker:
    def __init__(self, workdir: str, settings: dict):
        self.port = free_port()
        self.conf = os.path.join(workdir, "mosquitto.conf")
        self.log = os.path.join(workdir, "mosquitto.log")
        self.unix = os.path.join(workdir, "mqtt.sock")
        lines = [f"listener {self.port} 127.0.0.1", f"listener 0 {self.unix}", "allow_anonymous true",
                 "sys_interval 1", f"persistence_location {workdir}/",
                 "log_type error", "log_type warning", "log_type notice"]
        if os.geteuid() == 0:
            lines.append("user root")
        lines += [f"{k} {v}" for k, v in settings.items()]
        with open(self.conf, "w") as f:
            f.write("\n".join(lines) + "\n")
        self.proc: subprocess.Popen | None = None

    def start(self) -> None:
        self.proc = subprocess.Popen([MOSQUITTO, "-c", self.conf],
                                     stdout=open(self.log, "a"), stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            try:
                socket.create_connection(("127.0.0.1", self.port), 0.2).close()
                return
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("mosquitto didn't start; see " + self.log)

    def stop(self, crash: bool = False) -> None:
        if self.proc:
            # SIGTERM saves the database when persistent; SIGKILL is a crash.
            self.proc.send_signal(signal.SIGKILL if crash else signal.SIGTERM)
            self.proc.wait(10)
            self.proc = None

    def rss_kib(self) -> int:
        with open(f"/proc/{self.proc.pid}/status") as f:
            for line in f:
                if line.startswith("VmRSS:"):
                    return int(line.split()[1])
        return 0


def client(cid: str, **kw) -> mqtt.Client:
    return mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=cid,
                       protocol=mqtt.MQTTv5, **kw)


def connect(c: mqtt.Client, port: int, keep_alive: int = 60, persistent: bool = False,
            receive_max: int = 0) -> bool:
    """Connect, stepping the loop by hand; returns the CONNACK's session present."""
    props = None
    if persistent:
        props = Properties(PacketTypes.CONNECT)
        props.SessionExpiryInterval = 7 * 24 * 3600
        if receive_max:
            props.ReceiveMaximum = receive_max
    result = {}
    c.on_connect = lambda cl, ud, flags, rc, p: result.update(rc=rc, present=flags.session_present)
    c.connect("127.0.0.1", port, keep_alive, clean_start=not persistent, properties=props)
    deadline = time.monotonic() + 5
    while "rc" not in result and time.monotonic() < deadline:
        c.loop(0.05)
    if result.get("rc") != 0:
        raise RuntimeError(f"{c._client_id!r}: CONNACK {result.get('rc')}")
    return result["present"]


@dataclass
class Received:
    qos1: list = field(default_factory=list)    # sequence numbers, in arrival order
    qos0: list = field(default_factory=list)
    dups: int = 0
    last: float = 0.0


WINDOW = 16                 # the noack mode's Receive Maximum


class Forwarder:
    def __init__(self, port: int, keep_alive: int, mode: str = "read"):
        self.port, self.keep_alive = port, keep_alive
        self.noack = mode == "noack"
        self.holding = False            # noack: QoS 1 not acknowledged now
        self.held: list[int] = []
        self.got = Received()
        self.q0_in_stall = 0
        self.c = self._new()

    def _new(self) -> mqtt.Client:
        c = client(FWD_ID, manual_ack=self.noack)
        c.on_message = self._message
        return c

    def _connect(self) -> bool:
        return connect(self.c, self.port, self.keep_alive, persistent=True,
                       receive_max=WINDOW if self.noack else 0)

    def _message(self, cl, ud, msg) -> None:
        kind, seq = msg.payload[:12].decode().split(":")[:2]
        (self.got.qos1 if kind == "q1" else self.got.qos0).append(int(seq))
        self.got.dups += msg.dup
        self.got.last = time.monotonic()
        if self.holding and msg.qos == 0:
            self.q0_in_stall += 1
        if self.noack and msg.qos == 1:
            if self.holding:
                self.held.append(msg.mid)
            else:
                cl.ack(msg.mid, msg.qos)

    def start(self) -> None:
        self._connect()
        self.c.subscribe(FILTER, qos=1)
        for _ in range(20):
            self.c.loop(0.05)

    def stall(self, mode: str) -> None:
        if mode == "noack":
            self.holding = True
            self.c.loop_start()             # keeps reading through the stall
        if mode == "disconnect":
            self.c.disconnect()
            self.c.loop(0.1)
        # read: simply stop calling loop(); drop: the socket is closed later

    def resume(self, mode: str) -> dict:
        """Read until the broker is quiet; returns what the resume saw."""
        info = {}
        if mode == "noack":
            self.c.loop_stop()
            info["held_in_stall"] = len(self.held)
            info["qos0_read_in_stall"] = self.q0_in_stall
            self.holding = False
            for mid in self.held:           # the cloud is back: acknowledge
                self.c.ack(mid, 1)
            self.held.clear()
        if mode in ("disconnect", "drop") or not self.c.is_connected():
            if mode == "drop":
                self.c.socket().close()                 # unread data thrown away, no DISCONNECT
            self.c = self._new()
            info["session_present"] = self._connect()
        else:
            # Did the broker drop us while we weren't reading? Read once to see.
            self.c.loop(0.05)
            if not self.c.is_connected():
                info["dropped_by_broker"] = True
                self.c = self._new()
                info["session_present"] = self._connect()
        self.got.last = time.monotonic()
        while time.monotonic() - self.got.last < QUIET_S:
            self.c.loop(0.05)
            if not self.c.is_connected():
                info["dropped_by_broker"] = True
                self.c = self._new()
                info["session_present"] = self._connect()
        return info


class Sys:
    """The broker's $SYS counters."""

    TOPICS = ["$SYS/broker/publish/messages/dropped", "$SYS/broker/store/messages/count",
              "$SYS/broker/store/messages/bytes"]

    def __init__(self, port: int):
        self.values: dict[str, str] = {}
        self.c = client("stall-check-sys")
        self.c.on_message = lambda cl, ud, m: self.values.__setitem__(m.topic.rsplit("/", 2)[-2] + "/" + m.topic.rsplit("/", 1)[-1], m.payload.decode())
        self.c.connect("127.0.0.1", port)
        self.c.loop_start()
        for t in self.TOPICS:
            self.c.subscribe(t)

    def snapshot(self, wait: float = 1.5) -> dict[str, str]:
        time.sleep(wait)                                # sys_interval is 1 s
        return dict(self.values)

    def close(self) -> None:
        self.c.loop_stop()
        self.c.disconnect()


def publish_all(port: int, s: Scenario) -> None:
    """Publish the scenario's messages, interleaved, and wait for every PUBACK."""
    pub = client("stall-check-pub")
    pub.max_inflight_messages_set(100)
    pub.max_queued_messages_set(0)
    connect(pub, port)
    pub.loop_start()
    pad = b"x" * max(0, s.payload - 16)
    infos = []
    n = max(s.qos1, s.qos0)
    for i in range(n):
        if i < s.qos1:
            infos.append(pub.publish(f"cloud/out/q1/{i % 8}", b"q1:%d:" % i + pad, qos=1))
        if i < s.qos0:
            pub.publish(f"cloud/out/q0/{i % 8}", b"q0:%d:" % i + pad, qos=0)
    for info in infos:
        info.wait_for_publish(30)
    pub.loop_stop()
    pub.disconnect()


def run(s: Scenario) -> dict:
    with tempfile.TemporaryDirectory(prefix="stall-") as work:
        broker = Broker(work, s.broker)
        broker.start()
        try:
            fwd = Forwarder(broker.port, s.keep_alive, s.mode)
            fwd.start()
            sys_ = Sys(broker.port)
            before = sys_.snapshot()
            rss0 = broker.rss_kib()

            fwd.stall(s.mode)
            t0 = time.monotonic()
            publish_all(broker.port, s)
            publish_s = time.monotonic() - t0
            if s.stall_s:
                time.sleep(s.stall_s)
            during = sys_.snapshot()
            rss1 = broker.rss_kib()

            if s.restart:
                sys_.close()
                broker.stop(s.crash)
                broker.start()
                sys_ = Sys(broker.port)
            info = fwd.resume(s.mode)
            after = sys_.snapshot()
            sys_.close()
            fwd.c.disconnect()
        finally:
            broker.stop()

    got = fwd.got
    q1 = set(got.qos1)
    in_order = all(a < b for a, b in zip(got.qos1, got.qos1[1:]))
    return {
        "qos1": f"{len(q1)}/{s.qos1}",
        "qos1_lost": s.qos1 - len(q1),
        "qos1_twice": len(got.qos1) - len(q1),
        "qos1_in_order": in_order,
        "qos0": f"{len(set(got.qos0))}/{s.qos0}",
        "dup_flag": got.dups,
        "broker_dropped": int(after.get("messages/dropped", during.get("messages/dropped", "0")))
                          - int(before.get("messages/dropped", "0")),
        "stored_in_stall": during.get("messages/count", "?"),
        "broker_rss_grew_kib": rss1 - rss0,
        "publish_s": round(publish_s, 2),
        **info,
    }


def main(names: list[str]) -> int:
    chosen = [s for s in SCENARIOS if not names or s.name in names]
    if not chosen:
        print("scenarios:", ", ".join(s.name for s in SCENARIOS))
        return 2
    out = subprocess.run([MOSQUITTO, "-h"], capture_output=True, text=True).stdout.splitlines()[0]
    print(out)
    for s in chosen:
        print(f"\n== {s.name}: {s.what}")
        print(f"   mode={s.mode} qos1={s.qos1} qos0={s.qos0} payload={s.payload} "
              f"keep_alive={s.keep_alive} broker={s.broker or 'defaults'}")
        try:
            r = run(s)
        except Exception as e:      # report and go on with the next scenario
            print(f"   FAILED: {e!r}")
            continue
        for k, v in r.items():
            print(f"   {k:22} {v}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
