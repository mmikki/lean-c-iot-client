"""Authentication and authorization end to end: what the device offers in
its handshake (TLS-2, TLS-6), a server certificate that isn't for a server
(TLS-4), and the broker's access rules refusing what the device may not do
or what another device tries (REG-2, CLOUD-6); the simple model's in
simple/test_simple_security.py. The unit tests cover the chain, names and
dates (tests/unit/test_tls.c), the token (ID-3, ID-4) and each refusal
code (tests/unit/test_resume.c)."""

from __future__ import annotations

import pytest

from conftest import ACL, SERIAL, TELEMETRY, TOKEN
from recon_bridge import Bridge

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


@pytest.mark.parametrize(("option", "check"), [("--pin-file", "login"), ("--token", "token"), ("--key", "key")])
def test_without_its_identity_it_says_which_check_failed_and_never_connects(device, link, tmp_path, option, check):
    """ID-12: a wrong PIN, or no such token or key. The unit tests cover the
    other checks (tests/unit/test_identity.c)."""
    wrong = "no-such-thing"
    if option == "--pin-file":
        if TOKEN == "tpm":
            pytest.skip("the TPM's library writes its own lines about a wrong PIN on the device's stderr")
        wrong = tmp_path / "wrong-pin"
        wrong.write_text("000000")
    device.start(option, wrong)   # the later of two options counts

    device.wait_for_log("identity.failed", check=check, level="error")
    device.wait_for_exit(code=1)
    assert not link.attempts()


@pytest.mark.parametrize("broker_cert", ["client-only", "no-signature"], indirect=True)
def test_refuses_a_server_certificate_not_for_a_tls_server(device, link, broker):
    """For TLS clients only (extended key usage), or a key that may not sign
    (key usage). Mbed TLS's own server won't present either, so the unit
    tests can't: OpenSSL's will."""
    device.start()

    failed = device.wait_for_log("conn.failed", reason="tls_verify", timeout=10)
    assert failed.get("state") == "tls_handshake"
    device.expect_no_log("mqtt.connect_sent", duration=0.5)


@pytest.mark.parametrize("broker_cert", ["gw-0002", "valid"], indirect=True)
def test_takes_either_of_two_gateways_and_no_other_server(device, link, broker, request):
    """TLS-12: two gateways behind one address, each with its own certificate.
    The device looks the address up, and expects their names."""
    device.start("--server-name", "gw-0001.test", "--server-name", "gw-0002.test")

    if "gw-0002" in request.node.name:
        device.wait_connected()
    else:   # a certificate for the host itself, from the same CA
        failed = device.wait_for_log("conn.failed", reason="tls_verify", timeout=10)
        assert failed.get("state") == "tls_handshake"
        device.expect_no_log("mqtt.connect_sent", duration=0.5)


@pytest.mark.emqx
def test_another_device_can_neither_answer_for_the_cloud_nor_reconcile_this_one(device, link, handler, cloud,
                                                                                  other_device, tmp_path):  # fmt: skip
    """SN-0002, with a valid IDevID of its own, tries to register SN-0001
    and change its configuration, even knowing the request ID. The simple
    model's twin is in simple/test_simple_security.py."""
    assert ACL[1] == "pattern read c2d/%u/#"  # devices write no c2d topic at all
    bridge = Bridge(cloud, SERIAL)
    device.start("--register", "--reg-ack-timeout", 5000, "--state-dir", tmp_path)
    registration = handler.registration()

    other_device.publish(f"c2d/{SERIAL}/register/ack",
                         {"v": 1, "req": registration["req"], "result": "stored", "time": "2026-12-08T10:00:00Z"},
                         qos=0)  # fmt: skip
    device.expect_no_log("app.registered", duration=1)
    device.expect_no_log("reg.ignored", duration=0.1)  # it never arrived

    handler.ack(registration["req"])
    bridge.cloud.registered(SERIAL, registration["config"])
    device.wait_for_log("app.registered")
    bridge.take("state")
    device.wait_for_log("recon.received", msg="state_ack")  # the cloud's, before the other device's try
    other_device.publish(f"c2d/{SERIAL}/cfg/change", b"\xa0", qos=0)
    device.expect_no_log("recon.received", duration=1)  # it never arrived
    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)  # the cloud's own
    cloud.wait_for_publish(TELEMETRY)
    other_device.expect_no_publish(f"+/{SERIAL}/#", duration=0.1)  # read nothing of SN-0001's
