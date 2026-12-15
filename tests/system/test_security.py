"""Authentication and authorization end to end: what the device offers in
its handshake (TLS-2, TLS-6), a server certificate that isn't for a server
(TLS-4), and Mosquitto's access rules refusing what the device may not do
(REG-4, REG-6) or what another device tries (REG-2, CLOUD-6). The
unit tests cover the chain, names and dates (tests/unit/test_tls.c), the
token (ID-3, ID-4) and each refusal code (tests/unit/test_resume.c)."""

from __future__ import annotations

import pytest

from tiny_test_harness.mqtt_codec import Packet

from conftest import ACL, REGISTER, SERIAL, TELEMETRY, V311

# TLS-6: ECDHE with AES-GCM, or ChaCha20-Poly1305; TLS 1.3's suites; the
# renegotiation SCSV, which is no suite.
ALLOWED_SUITE_PARTS = ("_GCM_", "CHACHA20_POLY1305")


def suite_allowed(name: str) -> bool:
    if name == "TLS_EMPTY_RENEGOTIATION_INFO_SCSV":
        return True
    if not any(part in name for part in ALLOWED_SUITE_PARTS):
        return False
    return name.startswith("TLS_AES_") or name.startswith("TLS_CHACHA20_") or name.startswith("TLS_ECDHE_")


def test_offers_only_tls_1_2_and_later_and_only_ecdhe_with_aead(device, link, broker):
    device.start()

    hello = link.wait_for_client_hello()
    assert set(hello.versions) <= {"TLS 1.3", "TLS 1.2"}
    assert "TLS 1.2" in hello.versions
    refused = [c for c in hello.ciphers if not suite_allowed(c)]
    assert not refused, f"offered: {refused}"
    device.wait_connected()


@pytest.mark.parametrize("broker_cert", ["client-only", "no-signature"], indirect=True)
def test_refuses_a_server_certificate_not_for_a_tls_server(device, link, broker):
    """For TLS clients only (extended key usage), or a key that may not sign
    (key usage). Mbed TLS's own server won't present either, so the unit
    tests can't: OpenSSL's will."""
    device.start()

    failed = device.wait_for_log("conn.failed", reason="tls_verify", timeout=10)
    assert failed.get("state") == "tls_handshake"
    device.expect_no_log("mqtt.connect_sent", duration=0.5)


@pytest.mark.simple  # its config/+ subscription
def test_a_refused_subscription_of_the_registration_refuses_it(device, link, mqtt_proxy, cloud):
    """A broker whose rules leave out c2d/{serial}/config/+. Mosquitto's
    access rules grant such a SUBSCRIBE and then deliver nothing, so the
    proxy answers it with the refusal a broker such as AWS IoT Core sends
    (REG-4, REG-6)."""
    refused = 0x80 if V311 else 0x87  # failure; not authorised
    config = f"c2d/{SERIAL}/config/+"
    rule = mqtt_proxy.intercept(
        "SUBSCRIBE", sender="client",
        where=lambda p: any(s["topic_filter"] == config for s in p.fields["subscriptions"]))  # fmt: skip
    device.start("--register", "--reg-ack-timeout", 1000)

    held = rule.wait()
    codes = [refused if s["topic_filter"] == config else s["qos"] for s in held.fields["subscriptions"]]
    held.answer(Packet("SUBACK", {"packet_id": held.fields["packet_id"], "reason_codes": codes}))
    device.wait_for_log("app.registration_refused", reason="subscription refused")
    cloud.expect_no_publish(REGISTER, duration=1)


@pytest.mark.simple  # its config/{domain} topics
def test_another_device_can_neither_answer_for_the_cloud_nor_read_this_ones(device, link, handler, cloud,
                                                                             other_device):  # fmt: skip
    """SN-0002, with a valid IDevID of its own, tries to register SN-0001
    and configure it, even knowing the request ID."""
    assert ACL[1] == "pattern read c2d/%u/#"  # devices write no c2d topic at all
    device.start("--register", "--reg-ack-timeout", 5000)
    req = handler.registration()["req"]

    other_device.publish(f"c2d/{SERIAL}/register/ack",
                         {"v": 1, "req": req, "result": "stored", "time": "2026-12-08T10:00:00Z"}, qos=0)  # fmt: skip
    other_device.publish(f"c2d/{SERIAL}/config/telemetry",
                         {"v": 1, "version": "66", "settings": {"interval_s": 1}}, qos=0)  # fmt: skip
    device.expect_no_log("app.registered", duration=1)
    device.expect_no_log("reg.ignored", duration=0.1)  # it never arrived

    handler.ack(req)
    device.wait_for_log("app.registered")
    handler.enable_telemetry()
    device.wait_for_log("app.config", domain="telemetry", version="1")  # the cloud's own
    other_device.publish(f"c2d/{SERIAL}/config/telemetry",
                         {"v": 1, "version": "67", "settings": {"enabled": False}}, qos=0)  # fmt: skip
    cloud.wait_for_publish(TELEMETRY)
    device.expect_no_log("app.config", duration=1)
    other_device.expect_no_publish(f"+/{SERIAL}/#", duration=0.1)  # read nothing of SN-0001's
