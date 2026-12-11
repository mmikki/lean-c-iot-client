"""PoC-3, question 3: the forwarder's local leg in the client's loop, on
libmosquitto (fwd_proto.c, option B: "mosq") and on our own client over
coreMQTT's codec (fwd_core.c, option C: "core"), against the system tests'
cloud broker and a real local Mosquitto. Every scenario runs both.

    scripts/podman.sh sh -c 'cd poc/forwarding/leg && python3 -m pytest -q -s -p no:cacheprovider'

FWD_PROTO and FWD_CORE name the binaries (in build/fwd-proto by default).

- steady, cloud-held-5s: nothing lost (question 3);
- killed: the cloud is held, so the window fills, and the forwarder is
  killed (SIGKILL), its held bytes dropped, and started again. What it
  had taken from the local broker but the cloud hadn't is lost, unless
  it acknowledges only what the cloud has (option C);
- queue-tight: the cloud is held for 10 s, QoS 0 is 1.9 KB (the client
  takes 2 KB, IOTC_TX_QUEUE), more than the socket buffer holds, and the local broker's queue (max_queued_messages)
  holds the QoS 1 backlog but not the QoS 0 too. A forwarder that stops
  reading lets QoS 0 crowd QoS 1 out (finding 3); one that keeps reading
  and lets Receive Maximum hold QoS 1 back may not. queue-tight-q1-only
  is the same without QoS 0: what the queue loses by itself.
"""

from __future__ import annotations

import os
import ssl
import tempfile
import threading
import time
from pathlib import Path

import paho.mqtt.client as mqtt
import pytest
from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding
from tiny_test_harness import DutProcess

from conftest import SERIAL
from stall_check import Broker

ROOT = Path(__file__).parents[3]
BINARIES = {
    "mosq": Path(os.environ.get("FWD_PROTO", ROOT / "build/fwd-proto/fwd-proto")),
    "core": Path(os.environ.get("FWD_CORE", ROOT / "build/fwd-proto/fwd-core")),
}
WINDOW = 16
RATE = 200          # QoS 1 and QoS 0 each, a second
SECONDS = 10


class Recorder:
    """The cloud application: what arrives under d2c/{serial}/fwd/."""

    def __init__(self, broker, server_ca):
        ctx = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
        server_ca.configure_trust(ctx)
        ctx.check_hostname = False
        server_ca.issue_cert("cloud", common_name="cloud").configure_cert(ctx)
        self.q1: list[int] = []
        self.q0: list[int] = []
        self.t1: list[float] = []
        self.c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="recorder", protocol=mqtt.MQTTv5)
        self.c.tls_set_context(ctx)
        self.c.on_message = self._message
        self.c.connect("localhost", broker.port)
        self.c.subscribe(f"d2c/{SERIAL}/fwd/#", qos=1)
        self.c.loop_start()
        time.sleep(0.5)

    def _message(self, cl, ud, m) -> None:
        kind, seq = m.payload.decode().split(":")[:2]
        (self.q1 if kind == "q1" else self.q0).append(int(seq))
        if kind == "q1":
            self.t1.append(time.monotonic())

    def longest_gap(self) -> float:
        return max((b - a for a, b in zip(self.t1, self.t1[1:])), default=0.0)

    def close(self) -> None:
        self.c.loop_stop()
        self.c.disconnect()


def publish(port: int, seconds: float, q0_size: int | None = 100) -> tuple[int, int]:
    pub = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="local-app", protocol=mqtt.MQTTv5)
    pub.max_inflight_messages_set(1000)
    pub.connect("127.0.0.1", port)
    pub.loop_start()
    t0 = time.monotonic()
    i = 0
    while (t := time.monotonic() - t0) < seconds:
        while i < t * RATE:
            pub.publish(f"cloud/out/telemetry/{i % 4}", f"q1:{i}:".encode() + b"x" * 100, qos=1)
            if q0_size is not None:
                pub.publish(f"cloud/out/status/{i % 4}", f"q0:{i}:".encode() + b"x" * q0_size, qos=0)
            i += 1
        time.sleep(0.002)
    time.sleep(0.5)
    pub.loop_stop()
    pub.disconnect()
    return i, i if q0_size is not None else 0


SCENARIOS = {
    #                  local broker's queue, cloud held (s), forwarder killed, QoS 0 size
    "steady":        (100_000, 0, False, 100),
    "cloud-held-5s": (100_000, 5, False, 100),
    "killed":        (100_000, 5, True, 100),
    "queue-tight":   (2_500, 10, False, 1900),
    "queue-tight-q1-only": (2_500, 10, False, None),
}


@pytest.fixture(params=SCENARIOS)
def scenario(request):
    return request.param


@pytest.fixture
def local_broker(scenario):
    with tempfile.TemporaryDirectory(prefix="local-") as work:
        b = Broker(work, {"persistence": "true", "max_queued_messages": SCENARIOS[scenario][0]})
        b.start()
        yield b
        b.stop()


@pytest.fixture(params=BINARIES)
def forwarder(request, journal, tmp_path, token, link, server_ca, local_broker):
    binary = BINARIES[request.param]
    if not binary.exists():
        pytest.fail(f"{binary} not built: see CMakeLists.txt")
    anchor = tmp_path / "server-root.der"
    anchor.write_bytes(x509.load_pem_x509_certificate(server_ca.cert_pem.bytes()).public_bytes(Encoding.DER))
    command = [binary, "--host", "localhost", "--port", link.port, "--ca", anchor,
               "--module", token.module, "--token", token.label, "--key", "idevid",
               "--pin-file", token.pin_file, "--session-expiry", "3600",
               "--local", local_broker.unix, "--window", WINDOW]  # fmt: skip
    with DutProcess(journal, command, name="forwarder", env=token.env, log_contract=False) as fwd:
        fwd.start()
        fwd.wait_for_log("conn.state", state="connected", timeout=15)
        time.sleep(1)                       # the local leg connects within a second
        yield request.param, fwd


def kill_and_restart(fwd, link) -> None:
    """A crash while the cloud is held: what the forwarder had sent never
    reaches the cloud (the proxy would otherwise forward it on release)."""
    fwd.kill()
    link.drop_connections()
    time.sleep(0.5)
    fwd.start()


def test_forwards_through_one_loop(forwarder, scenario, link, broker, server_ca, local_broker):
    impl, fwd = forwarder
    _, hold, kill, q0_size = SCENARIOS[scenario]
    rec = Recorder(broker, server_ca)
    timers = []
    if hold:
        timers += [threading.Timer(3, link.hold, args=("both",)), threading.Timer(3 + hold, link.release)]
    if kill:
        timers += [threading.Timer(4.5, kill_and_restart, args=(fwd, link))]   # the window is full
    try:
        for t in timers:
            t.start()
        sent1, sent0 = publish(local_broker.port, SECONDS, q0_size)
        deadline = time.monotonic() + 30
        while len(set(rec.q1)) < sent1 and time.monotonic() < deadline:
            time.sleep(0.2)
        time.sleep(1)
    finally:
        for t in timers:
            t.join()
        fwd.stop()
        rec.close()
    started = fwd.log_events("fwd.started")[-1]
    stats = fwd.log_events("fwd.stats")[-1]
    got1 = set(rec.q1)
    lost = sent1 - len(got1)
    print(f"\n{impl} {scenario}: qos1 {len(got1)}/{sent1} lost {lost} (twice {len(rec.q1) - len(got1)}, "
          f"in order {rec.q1 == sorted(rec.q1)}), qos0 {len(set(rec.q0))}/{sent0}, "
          f"longest QoS 1 gap {rec.longest_gap():.1f} s")
    print("started:", {k: v for k, v in started.fields.items() if k.endswith("size") or k == "window"})
    print("stats:", {k: v for k, v in stats.fields.items() if k not in ("level", "module", "event")})
    RESULTS.append((impl, scenario, len(got1), sent1, len(rec.q1) - len(got1), rec.q1 == sorted(rec.q1),
                    len(set(rec.q0)), sent0))
    if scenario == "killed" and impl == "mosq":
        assert lost <= WINDOW        # what it had taken, at most the window (finding 22)
    elif scenario.startswith("queue-tight"):
        pass                         # finding 3: QoS 0 crowds QoS 1 out; measured, not asserted
    else:
        assert lost == 0
    assert stats["q1_overflow"] == 0


RESULTS: list = []


def teardown_module() -> None:
    print("\nimpl scenario       qos1 got/sent  twice  in order  qos0 got/sent")
    for impl, scenario, got1, sent1, twice, ordered, got0, sent0 in RESULTS:
        print(f"{impl:4} {scenario:13} {got1:5}/{sent1:<5} {twice:6} {str(ordered):8} {got0:5}/{sent0}")
