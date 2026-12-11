"""PoC-3, question 4: Mosquitto's bridge and the forwarder under the same
faults.

Both forward cloud/out/X from a local Mosquitto to d2c/{serial}/fwd/X on a
"cloud" Mosquitto, over mutual TLS, through tiny-test-harness's TCP proxy,
which holds, drops or refuses the cloud connection on cue:

- bridge:    Mosquitto's own bridge, with question 5's settings
             (notifications off, no remote unsubscribe);
- forwarder: fwd_model.py, a model of the designed forwarder (the module
             isn't built yet), in its own process.

Both have the same window (20 in flight), keep-alive (10 s), reconnect
delay (1 to 10 s), and the same local broker settings: persistence on,
and a queue that doesn't overflow, except in outage-40. Both use key
files: question 5 covers the token. A local program publishes QoS 1 and QoS 0 at a steady rate; a cloud
application records what arrives, when, and how often.

    scripts/podman.sh sh -c 'cd poc/forwarding && python3 compare_check.py [SCENARIO ...] [--only bridge|forwarder]'
"""

from __future__ import annotations

import os
import signal
import statistics
import subprocess
import sys
import tempfile
import threading
import time
from dataclasses import dataclass, field

import paho.mqtt.client as mqtt
import trustme
from tiny_test_harness.journal import Journal
from tiny_test_harness.tcp_proxy import TcpProxy

from stall_check import Broker, free_port

SERIAL = "SN-0001"
RATE1 = 100             # QoS 1 a second
RATE0 = 100             # QoS 0 a second
QUIET_S = 3.0
DRAIN_MAX_S = 90.0


@dataclass
class Scenario:
    name: str
    what: str
    duration: float = 30.0                          # s of publishing
    faults: list[tuple[float, str, float]] = field(default_factory=list)  # (at, kind, length)
    broker: dict = field(default_factory=dict)


SCENARIOS = [
    Scenario("none", "no fault"),
    Scenario("hold-5", "the cloud goes silent for 5 s, the connection stays", faults=[(5, "hold", 5)]),
    Scenario("hold-30", "the cloud goes silent for 30 s: keep-alive ends the connection",
             duration=45, faults=[(5, "hold", 30)]),
    Scenario("outage-20", "the cloud connection drops, and is refused for 20 s",
             faults=[(5, "outage", 20)], duration=35),
    Scenario("outage-40", "as outage-20 for 40 s: 4000 QoS 1 for a queue of 1000",
             faults=[(5, "outage", 40)], duration=55, broker={"max_queued_messages": 1000}),
    Scenario("broker-crash", "outage, and the local broker killed in the middle (default autosave)",
             faults=[(5, "outage", 20), (15, "kill-broker", 1)], duration=35),
    Scenario("broker-crash-saved", "as broker-crash, the broker saving on every change",
             faults=[(5, "outage", 20), (15, "kill-broker", 1)], duration=35,
             broker={"autosave_interval": 1, "autosave_on_changes": "true"}),
    Scenario("forwarder-crash", "outage, and the forwarding component killed in the middle "
             "(the bridge: the broker)", faults=[(5, "outage", 20), (15, "kill-forwarder", 1)], duration=35),
]


class Cloud:
    """The cloud: a Mosquitto with a mutual-TLS listener behind the proxy,
    and a plain one for the cloud application that records arrivals."""

    def __init__(self, work: str, ca: trustme.CA):
        self.tls_port = free_port()
        cert = ca.issue_cert("127.0.0.1", "localhost")
        cert.private_key_and_cert_chain_pem.write_to_path(f"{work}/cloud.pem")
        ca.cert_pem.write_to_path(f"{work}/ca.pem")
        os.makedirs(os.path.join(work, "cloud"), exist_ok=True)
        # The plain listener is the cloud application's; the TLS one, after
        # it, is the device's, behind the proxy.
        self.broker = Broker(os.path.join(work, "cloud"), {
            "listener": f"{self.tls_port} 127.0.0.1",
            "cafile": f"{work}/ca.pem",
            "certfile": f"{work}/cloud.pem",
            "keyfile": f"{work}/cloud.pem",
            "require_certificate": "true",
            # The recording application must never be the bottleneck: the
            # bridge flushes a backlog faster than it reads.
            "max_queued_messages": 0,
        })
        self.broker.start()
        self.arrivals: list[tuple[str, int, float, float, bool]] = []   # kind, seq, published, arrived, dup
        self.app = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="cloud-app", protocol=mqtt.MQTTv5)
        self.app.on_message = self._message
        self.app.connect("127.0.0.1", self.broker.port)
        self.app.subscribe(f"d2c/{SERIAL}/fwd/#", qos=1)
        self.app.loop_start()

    def _message(self, cl, ud, m) -> None:
        kind, seq, pub_t = m.payload.decode().split(":")[:3]
        self.arrivals.append((kind, int(seq), float(pub_t), time.monotonic(), bool(m.dup)))

    def close(self) -> None:
        self.app.loop_stop()
        self.app.disconnect()
        self.broker.stop()


class Publisher(threading.Thread):
    """A local program publishing QoS 1 and QoS 0 at a steady rate."""

    def __init__(self, port: int, duration: float):
        super().__init__()
        self.port, self.duration = port, duration
        self.sent1 = self.sent0 = 0

    def run(self) -> None:
        pub = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="local-app", protocol=mqtt.MQTTv5)
        pub.max_inflight_messages_set(1000)
        pub.reconnect_delay_set(0.2, 1)
        pub.connect("127.0.0.1", self.port)
        pub.loop_start()
        t0 = time.monotonic()
        i1 = i0 = 0
        while (t := time.monotonic() - t0) < self.duration:
            while i1 < t * RATE1:
                info = pub.publish(f"cloud/out/q1/{i1 % 4}", f"q1:{i1}:{time.monotonic()}:".encode(), qos=1)
                i1 += 1
                self.sent1 += info.rc == mqtt.MQTT_ERR_SUCCESS or info.rc == mqtt.MQTT_ERR_NO_CONN
            while i0 < t * RATE0:
                info = pub.publish(f"cloud/out/q0/{i0 % 4}", f"q0:{i0}:{time.monotonic()}:".encode(), qos=0)
                i0 += 1
                self.sent0 += info.rc == mqtt.MQTT_ERR_SUCCESS
            time.sleep(0.005)
        time.sleep(1)
        pub.loop_stop()
        pub.disconnect()


class Path:
    """The local broker and the forwarding component, bridge or forwarder."""

    def __init__(self, kind: str, work: str, ca: trustme.CA, proxy_port: int, settings: dict):
        self.kind, self.work = kind, work
        dev = ca.issue_cert(SERIAL)
        dev.cert_chain_pems[0].write_to_path(f"{work}/dev.crt")
        dev.private_key_pem.write_to_path(f"{work}/dev.key")
        # A queue that never overflows, unless the scenario says otherwise:
        # overflow is the same broker's for both (stall_check.py).
        conf = {"persistence": "true", "max_queued_messages": 100_000, **settings}
        if kind == "bridge":
            conf.update({
                "connection": "cloud",
                "address": f"127.0.0.1:{proxy_port}",
                "remote_clientid": SERIAL,
                "bridge_protocol_version": "mqttv50",
                "cleansession": "false",
                "keepalive_interval": 10,
                "restart_timeout": "1 10",
                "notifications": "false",
                "bridge_attempt_unsubscribe": "false",
                "bridge_cafile": f"{work}/ca.pem",
                "bridge_certfile": f"{work}/dev.crt",
                "bridge_keyfile": f"{work}/dev.key",
                "topic": f"# out 1 cloud/out/ d2c/{SERIAL}/fwd/",
            })
        local = os.path.join(work, "local")
        os.makedirs(local, exist_ok=True)
        self.broker = Broker(local, conf)
        self.broker.start()
        self.proxy_port = proxy_port
        self.fwd: subprocess.Popen | None = None
        if kind == "forwarder":
            self.start_forwarder()

    def start_forwarder(self) -> None:
        here = os.path.dirname(os.path.abspath(__file__))
        self.fwd = subprocess.Popen(
            [sys.executable, os.path.join(here, "fwd_model.py"), str(self.broker.port), "127.0.0.1",
             str(self.proxy_port), f"{self.work}/ca.pem", f"{self.work}/dev.crt", f"{self.work}/dev.key",
             SERIAL, "20"])

    def kill_forwarder(self) -> None:
        if self.kind == "bridge":           # the bridge is the broker
            self.kill_broker()
            return
        self.fwd.kill()
        self.fwd.wait()

    def restart_forwarder(self) -> None:
        if self.kind == "bridge":
            self.broker.start()
        else:
            self.start_forwarder()

    def kill_broker(self) -> None:
        self.broker.stop(crash=True)

    def close(self) -> None:
        if self.fwd and self.fwd.poll() is None:
            self.fwd.send_signal(signal.SIGTERM)
            try:
                self.fwd.wait(5)
            except subprocess.TimeoutExpired:
                self.fwd.kill()
        if self.broker.proc:
            self.broker.stop()


def inject(s: Scenario, proxy: TcpProxy, path: Path, t0: float) -> None:
    """Run the scenario's faults at their times, from a thread."""
    events = []
    for at, kind, length in s.faults:
        events.append((at, kind, "start"))
        events.append((at + length, kind, "end"))
    for at, kind, edge in sorted(events):
        time.sleep(max(0.0, t0 + at - time.monotonic()))
        if (kind, edge) == ("hold", "start"):
            proxy.hold("both")
        elif (kind, edge) == ("hold", "end"):
            proxy.release()
        elif (kind, edge) == ("outage", "start"):
            proxy.refuse_connections()
            proxy.drop_connections()
        elif (kind, edge) == ("outage", "end"):
            proxy.accept_connections()
        elif (kind, edge) == ("kill-broker", "start"):
            path.kill_broker()
        elif (kind, edge) == ("kill-broker", "end"):
            path.broker.start()
        elif (kind, edge) == ("kill-forwarder", "start"):
            path.kill_forwarder()
        elif (kind, edge) == ("kill-forwarder", "end"):
            path.restart_forwarder()


def run(s: Scenario, kind: str) -> dict:
    with tempfile.TemporaryDirectory(prefix=f"cmp-{kind}-") as work:
        ca = trustme.CA()
        cloud = Cloud(work, ca)
        journal = Journal(os.path.join(work, "journal.db"))
        proxy = TcpProxy(journal, "127.0.0.1", cloud.tls_port, name="cloud-link")
        path = Path(kind, work, ca, proxy.port, s.broker)
        try:
            time.sleep(3)                   # both connect
            pub = Publisher(path.broker.port, s.duration)
            t0 = time.monotonic()
            faults = threading.Thread(target=inject, args=(s, proxy, path, t0))
            pub.start()
            faults.start()
            pub.join()
            faults.join()
            end = time.monotonic()
            last = len(cloud.arrivals)
            quiet_since = time.monotonic()
            while time.monotonic() - end < DRAIN_MAX_S:
                time.sleep(0.25)
                if len(cloud.arrivals) != last:
                    last, quiet_since = len(cloud.arrivals), time.monotonic()
                elif time.monotonic() - quiet_since > QUIET_S:
                    break
        finally:
            path.close()
            proxy.close()
            cloud.close()
        if os.environ.get("CMP_LOG"):           # the local broker's notices, for debugging
            with open(os.path.join(work, "local", "mosquitto.log")) as f:
                notes = [ln.rstrip() for ln in f if "PING" not in ln]
            print("\n".join(notes[:40]))
            with open(os.path.join(work, "local", "mosquitto.conf")) as f:
                print("".join(ln for ln in f if "queue" in ln))

    q1 = [a for a in cloud.arrivals if a[0] == "q1"]
    q0 = [a for a in cloud.arrivals if a[0] == "q0"]
    seqs = [a[1] for a in q1]
    unique = set(seqs)
    # First arrivals that come after a later message's: reordering, not
    # duplicates.
    behind, top, seen = 0, -1, set()
    for x in seqs:
        if x not in seen and x < top:
            behind += 1
        seen.add(x)
        top = max(top, x)
    lat = sorted(a[3] - a[2] for a in q1)
    last_arrival = max((a[3] for a in cloud.arrivals), default=end)
    return {
        "qos1": f"{len(unique)}/{pub.sent1}",
        "qos1_lost": pub.sent1 - len(unique),
        "qos1_twice": len(seqs) - len(unique),
        "qos1_out_of_order": behind,
        "qos0": f"{len(q0)}/{pub.sent0}",
        "latency_s_p50_max": (f"{statistics.median(lat):.2f} / {lat[-1]:.2f}" if lat else "-"),
        "caught_up_s_after_end": round(max(0.0, last_arrival - end), 1),
        "cloud_connections": len(proxy.attempts()),
        "lost_ranges": ranges(sorted(set(range(pub.sent1)) - unique)),
    }


def ranges(xs: list[int]) -> str:
    """Lost sequence numbers as ranges; at RATE1 a second, seq / RATE1 is
    when it was published."""
    out: list[str] = []
    for x in xs:
        if out and int(out[-1].split("-")[-1]) == x - 1:
            out[-1] = f"{out[-1].split('-')[0]}-{x}"
        else:
            out.append(str(x))
    return ",".join(out[:6]) + (",..." if len(out) > 6 else "") if out else "-"


def main(argv: list[str]) -> int:
    only = None
    if "--only" in argv:
        i = argv.index("--only")
        only = argv[i + 1]
        argv = argv[:i] + argv[i + 2:]
    chosen = [s for s in SCENARIOS if not argv or s.name in argv]
    if not chosen:
        print("scenarios:", ", ".join(s.name for s in SCENARIOS))
        return 2
    kinds = [k for k in ("bridge", "forwarder") if only in (None, k)]
    for s in chosen:
        print(f"\n== {s.name}: {s.what}", flush=True)
        for kind in kinds:
            try:
                r = run(s, kind)
            except Exception as e:
                print(f"   {kind:10} FAILED: {e!r}", flush=True)
                continue
            print(f"   {kind:10} " + "  ".join(f"{k}={v}" for k, v in r.items()), flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
