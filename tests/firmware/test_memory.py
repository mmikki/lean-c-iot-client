"""7e: the device's memory, in QEMU's Cortex-M4 (api-design.md, section 17;
requirements MEM-1, MEM-4, MEM-6). Only with the measurement firmware
(IOTC_FW_MEASURE=1, scripts/memory.sh firmware), which logs app.memory at
each connection and at the stop; the figures go to MEASURE_OUT as JSON.

- Mbed TLS's pool peak and the client task's stack over TLS 1.2 and 1.3,
  with the broker's certificate from the server CA's root, and from an
  intermediate CA the server sends too, as a cloud service does.
- The same with certificates as large as a real cloud's, and the device's
  own at their limit (docs/memory.md, section 2): the pool must hold them.
- MEM-4: MEM4_RECONNECTS dropped connections (1,000 by default), after
  which the pool, its peak and FreeRTOS's heap in use are as after the
  second connection, and the heap's peak at most one socket higher (R-19).
  The first also imports the token's key, which then stays.
- R-19: a second socket while the client connects again, and none after.
- The store, reconciliation and the health report (api-design.md, sections
  24 and 50): the PAL with LittleFS in it, and the stack a format, the
  store's writes and a report take.
"""

from __future__ import annotations

import json
import os
import ssl
import time
from pathlib import Path
from types import SimpleNamespace

import pytest
from cryptography import x509
from sized_certs import MESSAGE_LIMIT, CloudCert, LargestIdevids, der
from tiny_test_harness.mqtt_codec import Packet
from recon_bridge import Bridge
from system_conftest import COMMAND, REPLY, SERIAL, SERVER_NAMES, TELEMETRY, ping, pong

# A PUBLISH that fills one TLS record of 16,384 bytes, its largest: the
# payload, and the topic, the header and the properties' length.
FULL_RECORD_PAYLOAD = 16384 - 64
HEALTH = f"d2c/{SERIAL}/health"

pytestmark = pytest.mark.skipif(os.environ.get("IOTC_FW_MEASURE") != "1", reason="the measurement firmware only")

HEADER = 8 * 4  # the pool's block header on a Cortex-M4: eight 32-bit words
# One Plus-TCP socket on the heap: its receive and send streams
# (boards/mps2-an386/FreeRTOSIPConfig.h, 2,920 bytes each), and the socket,
# the streams' headers and heap_4's block headers, under 1 KiB (6,432 in all,
# measured in MEM-4, 2026-12-12).
ONE_SOCKET = 2 * (2 * 1460) + 1024
FIELDS = ("pool_size", "pool_peak", "pool_peak_blocks", "pool_used", "pool_blocks", "client_size", "pal_size",
          "reg_size", "health_size", "stack", "stack_size", "telemetry_stack", "heap_size", "heap_used", "heap_peak",
          "ip_stack", "ip_stack_size", "emac_stack_free", "buffers", "buffers_min_free")


@pytest.fixture
def chain(request) -> str:
    """Who issues the server's certificate: "root", the server CA, or
    "intermediate", a CA under it, which the server sends too; or "cloud",
    the largest certificates the client is documented to hold, the device's
    own too (sized_certs.py)."""
    return getattr(request, "param", "root")


@pytest.fixture
def proxy_cert(server_ca, chain):
    """The MQTT proxy's certificate, from the CA the test asks for."""
    if chain == "cloud":
        return CloudCert(server_ca, *SERVER_NAMES)
    issuer = server_ca if chain == "root" else server_ca.create_child_ca()
    return issuer.issue_cert(*SERVER_NAMES)


@pytest.fixture
def manufacturer(manufacturer, chain):
    if chain != "cloud":
        return manufacturer
    return SimpleNamespace(root=manufacturer.root, idevid_ca=LargestIdevids(manufacturer.idevid_ca))


def save(name: str, figures: dict) -> None:
    out = os.environ.get("MEASURE_OUT")
    if out:
        path = Path(out)
        results = json.loads(path.read_text()) if path.exists() else {}
        results[name] = figures
        path.write_text(json.dumps(results, indent=2) + "\n")


def figures_of(memory) -> dict:
    figures = {k: memory.get(k) for k in FIELDS}
    figures["pool_needed"] = figures["pool_peak"] + figures["pool_peak_blocks"] * HEADER
    return figures


@pytest.mark.needs("exit")
@pytest.mark.parametrize("chain", ["root", "intermediate"], indirect=True)
@pytest.mark.parametrize("proxy_tls_max", [ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3],
                         ids=["tls1.2", "tls1.3"], indirect=True)  # fmt: skip
def test_pool_and_stack(device, link, mqtt_proxy, cloud, proxy_tls_max, chain, request):
    save(request.node.callspec.id, session(device, mqtt_proxy, cloud))


@pytest.mark.needs("exit")
@pytest.mark.parametrize("chain", ["cloud"], indirect=True)
@pytest.mark.parametrize("proxy_tls_max", [ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3],
                         ids=["tls1.2", "tls1.3"], indirect=True)  # fmt: skip
def test_pool_with_a_clouds_certificates(device, link, mqtt_proxy, cloud, other_ca, proxy_tls_max, chain, request):
    """The most the client is documented to hold: the server's certificates
    as large as AWS IoT Core's, the device's own three as large as its send
    buffer takes, and a second trusted root."""
    second_root = der(x509.load_pem_x509_certificate(other_ca.cert_pem.bytes()))
    figures = session(device, mqtt_proxy, cloud, ca=[second_root, device.settings["ca"]])
    opened = device.log_events("identity.opened")[0]
    assert (opened.get("certs"), opened.get("bytes"), opened.get("limit")) == (3, MESSAGE_LIMIT, MESSAGE_LIMIT)
    save(request.node.callspec.id, figures)


def session(device, mqtt_proxy, cloud, **settings) -> dict:
    """The figures after a connection with a few messages and a full record."""
    device.start(publish_every=100, **settings)
    device.wait_connected()
    for seq in range(5):
        assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": seq}
    cloud.publish(COMMAND, ping(1), qos=1)
    pong(cloud.wait_for_publish(REPLY), 1)
    # A full TLS record, 16 KiB: decrypted, then dropped as larger than
    # the MQTT buffer (MQTT-8), on the same connection (R-18). An MQTT 5
    # broker keeps to the device's Maximum Packet Size, so the proxy sends
    # it, as a server that doesn't would.
    failed = len(device.log_events("conn.failed"))   # a first attempt may fail, as on any network
    mqtt_proxy.inject(Packet("PUBLISH", {"topic": COMMAND, "payload": b"x" * FULL_RECORD_PAYLOAD}))
    device.wait_for_log("mqtt.dropped", timeout=10)
    cloud.publish(COMMAND, ping(2), qos=1)
    pong(cloud.wait_for_publish(REPLY), 2)
    assert len(device.log_events("conn.failed")) == failed

    assert device.stop(timeout=10).code == 0
    figures = figures_of(device.wait_for_log("app.memory", when="stopped"))
    assert figures["pool_needed"] <= figures["pool_size"]
    return figures


def test_reconnects_leave_memory_as_it_was(device, link, broker, cloud):
    reconnects = int(os.environ.get("MEM4_RECONNECTS", "1000"))
    device.start(publish_every=100, keep_alive=10)
    first = device.wait_for_log("app.memory", when="connected", timeout=20)
    cloud.wait_for_publish(TELEMETRY)

    def reconnect(after: int):
        """The next connection after a drop. Its count may skip one, as a
        failed attempt counts too. QEMU's network has lost about 1 close in
        100, and the device then finds out by its next message or ping, or
        by the client's own timeouts, 30 s."""
        link.drop_connections()
        while True:
            memory = device.wait_for_log("app.memory", when="connected", timeout=45)
            if memory.get("connects") > after:
                return memory

    last = reconnect(first.get("connects"))
    second = figures_of(last)
    for _ in range(reconnects):
        last = reconnect(last.get("connects"))
    cloud.wait_for_publish(TELEMETRY)
    last = figures_of(last)

    save("reconnects", {"reconnects": reconnects, "second": second, "last": last})
    for k in ("pool_used", "pool_blocks", "pool_peak", "heap_used"):
        assert last[k] == second[k], (k, second[k], last[k])
    # The heap's peak may hold one socket more: a connection the client gave
    # up has up to 2 s to send its last bytes, while the new one opens
    # (CLOSE_LINGER_MS in pal/freertos/iotc_pal_freertos.c).
    assert second["heap_peak"] <= last["heap_peak"] <= second["heap_peak"] + ONE_SOCKET, \
        (second["heap_peak"], last["heap_peak"])


@pytest.mark.needs("cable")
def test_a_second_socket_only_while_it_connects_again(device, link, broker, lan):
    """R-19: the network is back just as the client gives the connection up.
    The old socket then still has its last bytes to send."""
    device.start(keep_alive=10)
    before = device.wait_for_log("app.memory", when="connected", timeout=20)
    lan.cable(False)
    device.wait_for_log("conn.failed", reason="ping_timeout", timeout=20)
    lan.cable(True)
    two = device.wait_for_log("app.memory", when="connected", timeout=20)
    save("two sockets", {"heap_peak": two["heap_peak"]})
    assert before["heap_used"] + ONE_SOCKET - 1024 < two["heap_used"] <= before["heap_used"] + ONE_SOCKET

    time.sleep(3)   # longer than the old socket has
    link.drop_connections()
    after = device.wait_for_log("app.memory", when="connected", timeout=45)
    assert after["heap_used"] == before["heap_used"]
    assert after["heap_peak"] <= before["heap_peak"] + ONE_SOCKET


@pytest.mark.needs("exit", "host-flash")
def test_with_reconciliation_and_the_store(device, link, handler, cloud, tmp_path):
    """The PAL with its store, and the client task's stack, with LittleFS
    formatting a new flash at the start and writing a change, and with the
    health report, which goes within a random minute."""
    bridge = Bridge(cloud, SERIAL)
    device.start(register=1, reg_ack_timeout=30000, flash_file=str(tmp_path / "flash.bin"), health=1, io=1)
    device.wait_for_log("store.formatted")
    bridge.registered(handler, timeout=20)
    bridge.take("state", timeout=20)
    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    bridge.take("state")
    cloud.wait_for_publish(HEALTH, 70)
    device.wait_for_log("health.sent")

    assert device.stop(timeout=10).code == 0
    save("tls1.3-recon-store", figures_of(device.wait_for_log("app.memory", when="stopped")))
