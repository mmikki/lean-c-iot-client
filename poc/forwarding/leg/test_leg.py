"""PoC-3, question 3: the forwarder's local leg on libmosquitto, in the
client's loop (fwd_proto.c), against the system tests' cloud broker and a
real local Mosquitto.

    scripts/podman.sh sh -c 'cd poc/forwarding/leg && python3 -m pytest -q -s -p no:cacheprovider'

FWD_PROTO names the binary (build/fwd-proto/fwd-proto by default).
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
FWD_PROTO = Path(os.environ.get("FWD_PROTO", ROOT / "build/fwd-proto/fwd-proto"))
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

    def close(self) -> None:
        self.c.loop_stop()
        self.c.disconnect()


def publish(port: int, seconds: float) -> tuple[int, int]:
    pub = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="local-app", protocol=mqtt.MQTTv5)
    pub.max_inflight_messages_set(1000)
    pub.connect("127.0.0.1", port)
    pub.loop_start()
    t0 = time.monotonic()
    i = 0
    while (t := time.monotonic() - t0) < seconds:
        while i < t * RATE:
            pub.publish(f"cloud/out/telemetry/{i % 4}", f"q1:{i}:".encode() + b"x" * 100, qos=1)
            pub.publish(f"cloud/out/status/{i % 4}", f"q0:{i}:".encode() + b"x" * 100, qos=0)
            i += 1
        time.sleep(0.002)
    time.sleep(0.5)
    pub.loop_stop()
    pub.disconnect()
    return i, i


@pytest.fixture
def local_broker():
    with tempfile.TemporaryDirectory(prefix="local-") as work:
        b = Broker(work, {"persistence": "true", "max_queued_messages": 100_000})
        b.start()
        yield b
        b.stop()


@pytest.fixture
def forwarder(journal, tmp_path, token, link, server_ca, local_broker):
    if not FWD_PROTO.exists():
        pytest.fail(f"{FWD_PROTO} not built: see CMakeLists.txt")
    anchor = tmp_path / "server-root.der"
    anchor.write_bytes(x509.load_pem_x509_certificate(server_ca.cert_pem.bytes()).public_bytes(Encoding.DER))
    command = [FWD_PROTO, "--host", "localhost", "--port", link.port, "--ca", anchor,
               "--module", token.module, "--token", token.label, "--key", "idevid",
               "--pin-file", token.pin_file, "--session-expiry", "3600",
               "--local", local_broker.unix, "--window", "16"]  # fmt: skip
    with DutProcess(journal, command, name="forwarder", env=token.env, log_contract=False) as fwd:
        fwd.start()
        fwd.wait_for_log("conn.state", state="connected", timeout=15)
        time.sleep(1)                       # the local leg connects within a second
        yield fwd


@pytest.mark.parametrize("hold", [0, 5], ids=["steady", "cloud-held-5s"])
def test_forwards_through_one_loop(forwarder, link, broker, server_ca, local_broker, hold):
    started = forwarder.log_events("fwd.started")[0]
    rec = Recorder(broker, server_ca)
    try:
        if hold:
            threading.Timer(3, link.hold, args=("both",)).start()
            threading.Timer(3 + hold, link.release).start()
        sent1, sent0 = publish(local_broker.port, SECONDS)
        deadline = time.monotonic() + 30
        while len(set(rec.q1)) < sent1 and time.monotonic() < deadline:
            time.sleep(0.2)
        time.sleep(1)
    finally:
        forwarder.stop()
        rec.close()
    stats = forwarder.log_events("fwd.stats")[-1]
    got1 = set(rec.q1)
    print(f"\n{hold=}: qos1 {len(got1)}/{sent1} (twice {len(rec.q1) - len(got1)}, "
          f"in order {rec.q1 == sorted(rec.q1)}), qos0 {len(set(rec.q0))}/{sent0}")
    print("started:", {k: started[k] for k in ("client_size", "window", "slot_size")})
    print("stats:", {k: v for k, v in stats.fields.items() if k not in ("level", "module", "event")})
    assert len(got1) == sent1
    assert stats["q1_overflow"] == 0
