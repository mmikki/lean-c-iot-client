"""Connecting: TLS with the IDevID from a factory token, trust both ways,
the device's own DNS server, a refused CONNACK, the backoff while the
broker is gone, a device refused again and again, and an HTTP CONNECT
proxy (CONN-1 to CONN-5, CONN-8 to CONN-10, TLS-1 to TLS-5, ID-1, EVT-5)."""

from __future__ import annotations

import base64
import ssl

import pytest
from conftest import (
    BACKOFF_BASE_MS, BACKOFF_MAX_MS, REFUSED_MS, SERIAL, TELEMETRY, V311, logged, revocation_lists,
)  # fmt: skip
from connect_proxy import ConnectProxy  # pytest puts this directory on sys.path
from tiny_test_harness.mqtt_codec import Packet


@pytest.mark.emqx
def test_connects_with_the_idevid_from_a_factory_token(device, link, broker, cloud, token):
    """Straight to the broker, which checks the chain against the
    manufacturer's root alone: the device sends its IDevID CA too."""
    device.start("--publish-every", 200)

    hello = link.wait_for_client_hello()
    assert hello.server_name == "localhost"
    assert link.wait_for_server_hello().attributes["version"] == "TLS 1.3"
    device.wait_for_log("identity.opened", key_bits=256, certs=2)
    device.wait_connected()
    # The IDevID's common name is the user name: the broker's rules let only
    # SN-0001 publish this, and refuse it another device's topics
    # (test_messages.py).
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}
    token.expect_protected_key("idevid")


@pytest.mark.parametrize("proxy_tls_max", [ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3],
                         ids=["tls1.2", "tls1.3"], indirect=True)  # fmt: skip
def test_presents_its_idevid_over_each_tls_version(device, link, mqtt_proxy, cloud, proxy_tls_max):
    device.start("--publish-every", 200)

    version = {ssl.TLSVersion.TLSv1_2: "TLS 1.2", ssl.TLSVersion.TLSv1_3: "TLS 1.3"}[proxy_tls_max]
    assert link.wait_for_server_hello().attributes["version"] == version
    device.wait_connected()
    handshakes = [r for r in mqtt_proxy.journal.records()
                  if r.test_id == mqtt_proxy.journal.test_id and r.channel == "mqtt" and r.type == "tls.handshake"]
    peer = handshakes[0].attributes["peer_certificate"]
    assert peer["serial_number"] == SERIAL
    assert peer["hardware_module_name"] == {"hw_type": "2.999.1", "hw_serial": SERIAL}
    connect = mqtt_proxy.wait_for_packet("CONNECT", sender="client")
    assert connect.fields["client_id"] == SERIAL
    assert connect.fields["keep_alive"] == 300
    assert connect.fields["protocol_level"] == (4 if V311 else 5)
    assert not connect.violations
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}


@pytest.mark.emqx
@pytest.mark.parametrize("broker_cert", ["untrusted"], indirect=True)
def test_refuses_a_server_it_doesnt_trust(device, link, broker):
    device.start()

    failed = device.wait_for_log("conn.failed", reason="tls_verify", timeout=10)
    assert failed.get("state") == "tls_handshake"
    device.wait_for_log("conn.failed", reason="tls_verify", timeout=10)  # and again, after the backoff
    device.expect_no_log("mqtt.connect_sent", duration=0.5)


@pytest.mark.parametrize("broker_trusts_device", [False], indirect=True)
def test_a_server_that_doesnt_trust_it_is_a_refusal(device, link, broker):
    # The server's alert, by its number: a refusal waits the refused delay
    # (CONN-10; api-design.md, section 28.2). Not marked emqx: the next
    # test meets the same refusal on both servers.
    device.start()

    failed = device.wait_for_log("conn.failed", reason="tls_refused", timeout=10)
    assert failed.get("error") in (40, 42, 43, 44, 45, 46, 48, 49, 116)
    assert REFUSED_MS / 2 <= failed.get("delay_ms") <= REFUSED_MS  # the first refusal, with jitter (CONN-10)
    assert failed.get("refusals") == 1
    device.expect_no_log("mqtt.connack", duration=0.5)


@pytest.mark.emqx
@pytest.mark.parametrize("broker_trusts_device", [False], indirect=True)
def test_a_refusal_is_heard_however_soon_the_server_closes(device, broker):
    """Straight to the broker, without `link`, whose delay hides it: the
    refusal and the close may come before the device has sent all of its
    handshake, and sending then fails before it has read them. By chance,
    so many times: 4% of them were lost before the fix (2026-12-25)."""
    device.start("--port", broker.port, "--backoff-refused", 1, "--backoff-refused-max", 1)

    for _ in range(200):
        failed = device.wait_for_log("conn.failed", timeout=10)
        assert failed.get("reason") == "tls_refused", failed.attributes


@pytest.mark.emqx
@pytest.mark.parametrize("broker_trusts_device", [False], indirect=True)
def test_a_refused_device_waits_longer_each_time_and_comes_back_when_let_in(
    device, link, broker, tmp_path, manufacturer, server_ca,
):  # fmt: skip
    """A device the broker has shut out, as a lost one would be (cloud-interop
    question 11): each refusal in a row doubles the delay's limit, up to
    the largest, with jitter below it (CONN-10). Once the broker trusts it
    again, it connects at its next attempt."""
    refused_max = 3 * REFUSED_MS  # limits: 1, 2, then 3 times the first
    device.start("--backoff-refused-max", refused_max)

    for n, limit in enumerate([REFUSED_MS, 2 * REFUSED_MS, refused_max, refused_max], start=1):
        failed = device.wait_for_log("conn.failed", reason="tls_refused", refusals=n, timeout=10)
        assert failed.get("error") in (40, 42, 43, 44, 45, 46, 48, 49, 116)
        assert limit / 2 <= failed.get("delay_ms") <= limit, f"refusal {n}"

    # Let in again: the broker trusts the manufacturer's root from its restart.
    cafile = tmp_path / "broker" / "clients-ca.pem"
    cafile.write_bytes(server_ca.cert_pem.bytes() + manufacturer.root.cert_pem)
    broker.restart()
    device.wait_connected(timeout=10)


@pytest.mark.parametrize("broker_checks_revocation", [True], indirect=True)
def test_a_revoked_device_is_refused_at_its_next_connection(
    device, link, broker, cloud, idevid, journal, manufacturer, server_ca,
):  # fmt: skip
    """The device's IDevID on its CA's revocation list, for a key known to
    be compromised (cloud guide, section 5). The broker checks only new
    connections: the one that is up stays, and the next is refused, by the
    broker's own word for it. The device takes that as any refusal
    (CONN-10), and connects at its next try once it is off the list, as a
    list withdrawn by mistake would have it.

    Not marked emqx: the test's EMQX has no revocation lists (emqx.py). Its
    refusal by an alert is in the test above."""
    refused_max = 3 * REFUSED_MS  # limits: 1, 2, then 3 times the first
    device.start("--publish-every", 200, "--backoff-refused-max", refused_max)
    device.wait_connected()

    broker.reload(revocation_lists=revocation_lists(manufacturer, server_ca, idevid))
    mark = journal.last_seq
    device.expect_no_log("conn.failed", duration=0.5)
    assert journal.wait(lambda r: r.channel == cloud.name and r.type == "mqtt.publish"
                        and r.attributes["topic"] == TELEMETRY, after=mark, timeout=5)  # fmt: skip

    link.drop_connections()  # it loses its connection, as it will some day
    for n, limit in enumerate([REFUSED_MS, 2 * REFUSED_MS, refused_max], start=1):
        failed = device.wait_for_log("conn.failed", reason="tls_refused", refusals=n, timeout=10)
        assert failed.get("error") == 44, "not the alert certificate_revoked"
        assert limit / 2 <= failed.get("delay_ms") <= limit, f"refusal {n}"

    broker.reload(revocation_lists=revocation_lists(manufacturer, server_ca))
    device.wait_connected(timeout=10)


def test_looks_the_broker_up_at_its_own_dns_server(device, link, broker, dns):
    device.start("--host", "broker.test", "--dns-server", f"127.0.0.1:{dns.port}")

    device.wait_for_log("dns.resolved", host="broker.test")
    device.wait_connected()
    assert {"host": "broker.test", "type": "A", "answered": True} in dns.queries()
    assert link.wait_for_client_hello().server_name == "broker.test"


@pytest.mark.skipif(V311, reason="MQTT 5's Server Reference")
def test_a_server_reference_is_said_and_not_followed(device, link, broker, dns, mqtt_proxy, journal):
    """CONN-11, cloud-interop.md question 6: a server can't move the device.
    Told to use another server, the device logs that it was, without the
    name, and reconnects to the host it was configured with, after the
    normal backoff: the other name is never even looked up."""
    device.start("--host", "broker.test", "--dns-server", f"127.0.0.1:{dns.port}")
    device.wait_connected()
    mark = journal.last_seq

    mqtt_proxy.inject(Packet("DISCONNECT", {"reason_code": 0x9C, "properties": {"server_reference": "evil.test"}}))
    said = logged(journal, "mqtt.server_reference", mark, reason_code=0x9C)
    assert "evil" not in str(said.attributes)  # the server's text isn't logged
    failed = logged(journal, "conn.failed", mark, reason="server_disconnect").attributes
    assert failed.get("delay_ms") <= BACKOFF_BASE_MS and not failed.get("refusals")
    logged(journal, "dns.resolved", mark, timeout=10, host="broker.test")
    logged(journal, "mqtt.connack", mark, timeout=10, reason_code=0)
    assert all(q["host"] != "evil.test" for q in dns.queries())


def test_a_refused_connack_waits_the_refused_delay(device, link, mqtt_proxy):
    # Not authorised. Either build reports MQTT 5's code (docs/log-events.md).
    rule = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start()

    rule.wait().replace(Packet("CONNACK", {"session_present": False, "reason_code": 5 if V311 else 0x87}))
    failed = device.wait_for_log("conn.failed", reason="connack_refused")
    assert failed.get("reason_code") == 0x87
    assert REFUSED_MS / 2 <= failed.get("delay_ms") <= REFUSED_MS  # the first refusal, with jitter (CONN-10)
    assert failed.get("refusals") == 1
    device.wait_connected()  # the next CONNACK goes through


@pytest.mark.emqx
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


# --- Through an HTTP CONNECT proxy (CONN-8) -----------------------------------------------


def test_connects_through_an_http_connect_proxy(device, link, broker, cloud, journal):
    """The proxy looks broker.test up itself: the device asks for the name
    and the port, and TLS runs end to end through the tunnel."""
    with ConnectProxy(journal, {"broker.test": "127.0.0.1"}) as proxy:
        device.start("--host", "broker.test", "--proxy", f"127.0.0.1:{proxy.port}", "--publish-every", 200)

        device.wait_for_log("proxy.reply", http_status=200)
        device.wait_connected()
        assert proxy.requests() == [{"method": "CONNECT", "target": f"broker.test:{link.port}",
                                     "host": f"broker.test:{link.port}", "with_credentials": False,
                                     "status": 200}]  # fmt: skip
        assert link.wait_for_client_hello().server_name == "broker.test"
        assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}


def test_authenticates_to_the_proxy_without_logging_the_credentials(device, link, broker, journal, tmp_path):
    """Basic credentials from a file (CONN-8); the journal removes a
    registered secret and marks the record, so a leak shows as the mark
    (LOG-4)."""
    credentials = "device:proxy-secret-4b2f"
    journal.add_secret(credentials, "proxy credentials")
    journal.add_secret(base64.b64encode(credentials.encode()).decode(), "proxy credentials, encoded")
    secret = tmp_path / "proxy.auth"
    secret.write_text(credentials + "\n")
    with ConnectProxy(journal, credentials=credentials) as proxy:
        device.start("--proxy", f"127.0.0.1:{proxy.port}", "--proxy-auth-file", secret)

        device.wait_connected()
        assert [r["status"] for r in proxy.requests()] == [200]
        assert proxy.requests()[0]["with_credentials"]
    for r in journal.records():
        if r.channel == device.name:
            assert "removed" not in r.attributes, f"the credentials in the device's {r.type}"


@pytest.mark.parametrize("status", [403, 407])
def test_a_refusing_proxy_is_a_failed_connection(device, link, broker, journal, status):
    """Without credentials, a proxy that wants them answers 407; either
    refusal fails the attempt, and the device tries again after its backoff."""
    with ConnectProxy(journal, credentials="device:x", refuse=403 if status == 403 else None) as proxy:
        device.start("--proxy", f"127.0.0.1:{proxy.port}")

        device.wait_for_log("proxy.reply", http_status=status)
        failed = device.wait_for_log("conn.failed", timeout=10)
        assert failed.get("state") == "tcp_connecting"
        device.wait_for_log("proxy.reply", http_status=status, timeout=10)  # and again, after the backoff
        device.expect_no_log("tcp.connected", duration=0.5)  # logged only once the tunnel is up
        assert {r["status"] for r in proxy.requests()} == {status}
