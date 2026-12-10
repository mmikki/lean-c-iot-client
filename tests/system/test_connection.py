"""Connecting: TLS with the IDevID from a factory token, trust both ways,
the device's own DNS server, a refused CONNACK, and the backoff while the
broker is gone (CONN-1 to CONN-5, CONN-9, TLS-1 to TLS-5, ID-1, EVT-5)."""

from __future__ import annotations

import ssl

import pytest
from conftest import (
    BACKOFF_BASE_MS, BACKOFF_MAX_MS, REFUSED_MS, SERIAL, TELEMETRY, V311,
)  # fmt: skip
from tiny_test_harness.mqtt_codec import Packet


def test_connects_with_the_idevid_from_a_factory_token(device, link, broker, cloud, token):
    """Straight to Mosquitto, which checks the chain against the
    manufacturer's root alone: the device sends its IDevID CA too."""
    device.start("--publish-every", 200)

    hello = link.wait_for_client_hello()
    assert hello.server_name == "localhost"
    assert link.wait_for_server_hello().attributes["version"] == "TLS 1.3"
    device.wait_for_log("identity.opened", key_bits=256, certs=2)
    device.wait_connected()
    broker.wait_for_log(f"u'{SERIAL}'")  # the IDevID's common name as the user name
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}
    token.expect_protected_key("idevid")


@pytest.mark.parametrize("proxy_tls_max", [ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3],
                         ids=["tls1.2", "tls1.3"], indirect=True)  # fmt: skip
def test_presents_its_idevid_over_each_tls_version(device, link, mqtt_proxy, cloud, proxy_tls_max):
    device.start("--publish-every", 200)

    version = {ssl.TLSVersion.TLSv1_2: "TLS 1.2", ssl.TLSVersion.TLSv1_3: "TLS 1.3"}[proxy_tls_max]
    assert link.wait_for_server_hello().attributes["version"] == version
    device.wait_connected()
    handshakes = [r for r in mqtt_proxy.journal.records() if r.channel == "mqtt" and r.type == "tls.handshake"]
    peer = handshakes[0].attributes["peer_certificate"]
    assert peer["serial_number"] == SERIAL
    assert peer["hardware_module_name"] == {"hw_type": "2.999.1", "hw_serial": SERIAL}
    connect = mqtt_proxy.wait_for_packet("CONNECT", sender="client")
    assert connect.fields["client_id"] == SERIAL
    assert connect.fields["keep_alive"] == 60
    assert connect.fields["protocol_level"] == (4 if V311 else 5)
    assert not connect.violations
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}


@pytest.mark.parametrize("broker_cert", ["untrusted"], indirect=True)
def test_refuses_a_server_it_doesnt_trust(device, link, broker):
    device.start()

    failed = device.wait_for_log("conn.failed", reason="tls_verify", timeout=10)
    assert failed.get("state") == "tls_handshake"
    device.wait_for_log("conn.failed", reason="tls_verify", timeout=10)  # and again, after the backoff
    device.expect_no_log("mqtt.connect_sent", duration=0.5)


@pytest.mark.parametrize("broker_trusts_device", [False], indirect=True)
def test_reports_a_server_that_doesnt_trust_it(device, link, broker):
    device.start()

    device.wait_for_log("conn.failed", reason="tls_alert", timeout=10)
    device.expect_no_log("mqtt.connack", duration=0.5)


def test_looks_the_broker_up_at_its_own_dns_server(device, link, broker, dns):
    device.start("--host", "broker.test", "--dns-server", f"127.0.0.1:{dns.port}")

    device.wait_for_log("dns.resolved", host="broker.test")
    device.wait_connected()
    assert {"host": "broker.test", "type": "A", "answered": True} in dns.queries()
    assert link.wait_for_client_hello().server_name == "broker.test"


def test_a_refused_connack_waits_the_refused_delay(device, link, mqtt_proxy):
    # Not authorised. Either build reports MQTT 5's code (docs/log-events.md).
    rule = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start()

    rule.wait().replace(Packet("CONNACK", {"session_present": False, "reason_code": 5 if V311 else 0x87}))
    failed = device.wait_for_log("conn.failed", reason="connack_refused")
    assert failed.get("reason_code") == 0x87
    assert failed.get("delay_ms") == REFUSED_MS
    device.wait_connected()  # the next CONNACK goes through


def test_backs_off_while_the_broker_is_gone_and_reconnects(device, link, broker):
    device.start()
    device.wait_connected()

    # Attempts that failed before it connected count too: the delay starts
    # again from its base only after a stable connection (CONN-3).
    earlier = len(device.log_events("conn.failed"))
    broker.stop()
    delays = [device.wait_for_log("conn.failed", timeout=10).get("delay_ms") for _ in range(5)]
    # Full jitter: attempt n waits at most base * 2^n, and never past the maximum.
    for n, delay in enumerate(delays, start=earlier):
        assert delay <= min(BACKOFF_BASE_MS << n, BACKOFF_MAX_MS), (earlier, delays)
    broker.start()
    device.wait_connected()
