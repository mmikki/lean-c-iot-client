"""TLS records larger than the device's receive buffer (TLS-9), and the build
with a 4 KiB buffer, which asks the server for records of at most 2 KiB
(IOTC_TLS_SMALL_RECORDS; scripts/memory.sh runs that one, with
IOTC_SMALL_RECORDS=1). Records' headers are in clear, so a relay between the
two sees their lengths."""

from __future__ import annotations

import json
import os
import socket
import threading

import pytest
from conftest import COMMAND, REPLY, ping, pong
from tiny_test_harness.mqtt_codec import Packet

pytestmark = pytest.mark.emqx

small_records = pytest.mark.skipif(os.environ.get("IOTC_SMALL_RECORDS") != "1",
                                   reason="the build with small records only")  # fmt: skip
ASKED = 2048
OVERHEAD = 24  # AES-GCM's in TLS 1.2: the explicit nonce and the tag


class Relay:
    """The device's network: passes bytes on, and notes the length of each
    TLS record from the server."""

    def __init__(self, port: int):
        self.to = port
        self.records: list[int] = []
        self.device: socket.socket | None = None
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

    def accept(self):
        while True:
            try:
                device, _ = self.listener.accept()
            except OSError:
                return
            self.device = device
            server = socket.create_connection(("127.0.0.1", self.to))
            threading.Thread(target=self.copy, args=(device, server, False), daemon=True).start()
            threading.Thread(target=self.copy, args=(server, device, True), daemon=True).start()

    def copy(self, source, sink, note):
        held = b""
        try:
            while data := source.recv(65536):
                if note:
                    held += data
                    while len(held) >= 5 and len(held) >= 5 + (size := int.from_bytes(held[3:5], "big")):
                        self.records.append(size)
                        held = held[5 + size:]
                sink.sendall(data)
        except OSError:
            pass
        for s in (source, sink):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


@pytest.fixture
def link(broker, request):
    proxied = "mqtt_proxy" in request.fixturenames
    relay = Relay(request.getfixturevalue("mqtt_proxy").port if proxied else broker.port)
    yield relay
    relay.listener.close()


@pytest.fixture
def started(device, link):
    device.start("--publish-every", 60000)
    device.wait_connected()
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    return device


def answers(cloud, ident):
    cloud.publish(COMMAND, ping(ident), qos=1)
    pong(cloud.wait_for_publish(REPLY), ident)


def test_a_record_too_large_has_its_own_reason(started, link, cloud):
    """A header that claims 16,640 bytes, the most TLS 1.3 allows: larger than
    any build's buffer. What the device sees from a server that ignores the
    request for small records."""
    link.device.sendall(bytes([23, 3, 3]) + (16640).to_bytes(2, "big"))
    failed = started.wait_for_log("conn.failed", timeout=10)
    assert (failed.get("reason"), failed.get("state")) == ("tls_record", "connected")
    started.wait_connected()
    answers(cloud, 1)


@small_records
def test_a_large_message_comes_in_small_records(started, mqtt_proxy, link, cloud):
    """From OpenSSL, as Mosquitto uses it."""
    mqtt_proxy.inject(Packet("PUBLISH", {"topic": COMMAND, "payload": b"x" * 16000}))
    started.wait_for_log("mqtt.dropped", timeout=10)
    answers(cloud, 1)
    assert ASKED <= max(link.records) <= ASKED + OVERHEAD
    assert not started.log_events("conn.failed")


@small_records
def test_the_broker_keeps_to_small_records(started, link, cloud):
    """EMQX, if not asked, joins small messages in one record, up to about 5 KB."""
    for i in range(100):
        cloud.publish(COMMAND, json.dumps({"do": "ping", "id": i, "x": "y" * 400}).encode(), qos=0)
    # Too many to answer them all: wait until all have come.
    cloud.publish(COMMAND, ping("end"), qos=1)
    started.wait_for_log("app.command", qos=1)
    started.wait_for_log("app.published")
    cloud.publish(COMMAND, ping("last"), qos=1)
    for _ in range(101):
        if cloud.wait_for_publish(REPLY).json()["id"] == "last":
            break
    assert max(link.records) <= ASKED + OVERHEAD
    assert not started.log_events("conn.failed")
