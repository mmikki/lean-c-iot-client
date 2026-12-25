"""Memory on Linux (api-design.md, section 14, 5d): Mbed TLS's pool peak
and the stack used, over a TLS 1.2 and a TLS 1.3 connection that publishes
telemetry and answers a command, with small certificates and with the
largest the client is documented to hold (sized_certs.py). Only with the measurement build
(IOTC_MEASURE=1, scripts/memory.sh); the figures go to MEASURE_OUT as JSON.

x86-64's pointers and size_t are twice a Cortex-M4's, so these are a first
figure, not the device's: those come in step 7, in QEMU.
"""

from __future__ import annotations

import json
import os
import ssl
from pathlib import Path
from types import SimpleNamespace

import pytest
from cryptography import x509
from sized_certs import MESSAGE_LIMIT, OVERSIZED_INTERMEDIATE, OVERSIZED_LEAF, CloudCert, LargestIdevids, der
from tiny_test_harness.mqtt_codec import Packet
from conftest import COMMAND, REPLY, SERVER_NAMES, TELEMETRY, ping, pong

# A PUBLISH that fills one TLS record of 16,384 bytes, its largest: the
# payload, and the topic, the header and the properties' length.
FULL_RECORD_PAYLOAD = 16384 - 64

pytestmark = pytest.mark.skipif(os.environ.get("IOTC_MEASURE") != "1", reason="the measurement build only")

# The build with a 4 KiB receive buffer (IOTC_TLS_SMALL_RECORDS, TLS-9).
SMALL_RECORDS = os.environ.get("IOTC_SMALL_RECORDS") == "1"

HEADER = 8 * 8  # the allocator's block header on x86-64: eight words


@pytest.fixture(params=["small", "cloud"])
def certificates(request) -> str:
    return request.param


@pytest.fixture
def proxy_cert(proxy_cert, server_ca, certificates):
    if certificates == "oversized":
        return CloudCert(server_ca, *SERVER_NAMES, leaf_size=OVERSIZED_LEAF, ca_size=OVERSIZED_INTERMEDIATE)
    return CloudCert(server_ca, *SERVER_NAMES) if certificates == "cloud" else proxy_cert


@pytest.fixture
def manufacturer(manufacturer, certificates):
    if certificates != "cloud":
        return manufacturer
    return SimpleNamespace(root=manufacturer.root, idevid_ca=LargestIdevids(manufacturer.idevid_ca))


@pytest.mark.parametrize("proxy_tls_max", [ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3],
                         ids=["tls1.2", "tls1.3"], indirect=True)  # fmt: skip
def test_pool_and_stack(device, link, mqtt_proxy, cloud, proxy_tls_max, certificates, other_ca, tmp_path, request):
    second_root = tmp_path / "second-root.der"
    second_root.write_bytes(der(x509.load_pem_x509_certificate(other_ca.cert_pem.bytes())))
    device.start("--publish-every", 100, *(["--ca", str(second_root)] if certificates == "cloud" else []))
    device.wait_connected()
    for seq in range(5):
        assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": seq}
    cloud.publish(COMMAND, ping(1), qos=1)
    pong(cloud.wait_for_publish(REPLY), 1)
    # A full TLS record, 16 KiB: decrypted, then dropped as larger than
    # the MQTT buffer (MQTT-8), on the same connection (R-18). An MQTT 5
    # broker keeps to the device's Maximum Packet Size, so the proxy sends
    # it, as a server that doesn't would.
    mqtt_proxy.inject(Packet("PUBLISH", {"topic": COMMAND, "payload": b"x" * FULL_RECORD_PAYLOAD}))
    device.wait_for_log("mqtt.dropped", timeout=10)
    cloud.publish(COMMAND, ping(2), qos=1)
    pong(cloud.wait_for_publish(REPLY), 2)
    assert not device.log_events("conn.failed")

    if certificates == "cloud":
        opened = device.log_events("identity.opened")[0]
        assert (opened.get("certs"), opened.get("bytes"), opened.get("limit")) == (3, MESSAGE_LIMIT, MESSAGE_LIMIT)

    assert device.stop().code == 0
    memory = device.wait_for_log("app.memory").fields
    figures = {k: memory[k] for k in ("pool_peak", "pool_blocks", "pool_size", "stack_init", "stack")}
    figures["pool_needed"] = memory["pool_peak"] + memory["pool_blocks"] * HEADER
    assert figures["pool_needed"] <= memory["pool_size"]

    out = os.environ.get("MEASURE_OUT")
    if out:
        path = Path(out)
        results = json.loads(path.read_text()) if path.exists() else {}
        results[request.node.callspec.id] = figures
        path.write_text(json.dumps(results, indent=2) + "\n")


@pytest.mark.parametrize("certificates", ["oversized"], indirect=True)
@pytest.mark.parametrize("proxy_tls_max", [ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3],
                         ids=["tls1.2", "tls1.3"], indirect=True)  # fmt: skip
def test_a_server_with_oversized_certificates_is_refused(device, link, mqtt_proxy, proxy_tls_max):
    # Genuine or hostile, it can't tell: refused, and tried again after the
    # backoff. The pool runs out, or with small records, the receive buffer,
    # which must hold the whole message, comes first.
    reason = "tls_record" if SMALL_RECORDS else "tls_memory"
    device.start()
    for _ in range(2):
        failed = device.wait_for_log("conn.failed", timeout=10)
        assert (failed.get("reason"), failed.get("state")) == (reason, "tls_handshake")
    device.expect_no_log("mqtt.connect_sent", duration=0.5)
    assert device.stop().code == 0
