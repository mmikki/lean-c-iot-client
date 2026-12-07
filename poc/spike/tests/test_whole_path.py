"""Spike, milestone 1: TLS in the event loop (requirements, section 6).

The device (src/) runs PoC-2's MQTT state machine over Mbed TLS 4.1, with
the handshake as one more state, stepped one Mbed TLS state at a time, and
the IDevID's key in a SoftHSM2 token behind PoC-1's PSA driver. These tests
check, against Mosquitto through tiny-test-harness's MQTT proxy, that:
- it connects over TLS 1.2 and 1.3 with the IDevID, sending its CA, and the
  key never leaves the token;
- nothing waits: the handshake runs in many short steps, also when its
  records arrive a few bytes at a time (question 1, EVT-4);
- PoC-2's session handling still works over TLS (MQTT-6), and keep-alive;
- a server the device doesn't trust is refused, and the client backs off
  with growing, randomised delays (TLS-4, CONN-3).
"""

from __future__ import annotations

import json
import time

import pytest

from conftest import CLIENT_ID, DEVICE_CN, KEY_LABEL, SEND_BUFFER, event, record_measurement

SLOW_STEP_US = 50_000   # a step this long would be a wait, even in a busy container
VERSION_NAMES = {"1.2": "TLSv1.2", "1.3": "TLSv1.3"}


def connected(dut, *, session_present: bool, after: int = 0):
    connack = event(dut, "mqtt.connack", after=after, timeout=10)
    assert connack["status"] == "MQTTSuccess"
    assert connack["session_present"] is session_present
    return connack


def proxy_handshake(journal, after: int, timeout: float = 10.0):
    """The proxy's first handshake record after seq `after`: the journal is
    shared by the whole run, so a test passes the seq it started at."""
    record = journal.wait(lambda r: r.type in ("tls.handshake", "tls.handshake_failed")
                          and r.channel == "mqtt", after=after, timeout=timeout)
    assert record is not None, "the proxy saw no TLS handshake"
    return record


@pytest.mark.parametrize("tls", ["1.2", "1.3"])
def test_connects_over_tls_with_the_idevid(journal, device, proxy, cloud, token, tls):
    start = journal.last_seq
    dut = device(publish_every=300, tls=tls)

    handshake = event(dut, "tls.handshake", timeout=10)
    assert handshake["version"] == VERSION_NAMES[tls]
    assert handshake["signatures"] == 1             # made in the token, inside the driver
    assert handshake["steps"] >= 10                 # one Mbed TLS state per loop step

    # The proxy, as the cloud service, checked the IDevID against the
    # manufacturer's root only: the device sent its IDevID CA too (ID-6).
    seen = proxy_handshake(journal, after=start)
    assert seen.type == "tls.handshake"
    assert seen.attributes["version"] == VERSION_NAMES[tls]
    assert seen.attributes["peer_certificate"]["common_name"] == DEVICE_CN
    assert seen.attributes["peer_certificate"]["not_after"].startswith("9999-12-31")

    connect = proxy.wait_for_packet("CONNECT", sender="client")
    assert connect["client_id"] == CLIENT_ID and connect["protocol_level"] == 5
    connected(dut, session_present=False)
    assert event(dut, "mqtt.suback")["granted"] == 1

    seq = cloud.wait_for_publish("poc/out").json()["seq"]
    assert event(dut, "mqtt.puback", seq=seq)
    cloud.publish("poc/in/greeting", b"hello", qos=1)
    assert event(dut, "mqtt.received", topic="poc/in/greeting")["payload"] == "hello"

    dut.stop()
    proxy.wait_for_packet("DISCONNECT", sender="client")
    stopped = event(dut, "client.stopped")
    worst = stopped["max_step_us"]
    assert stopped["heap_leaked"] == 0                 # Mbed TLS returned all its heap
    stats = dut.log_events("loop.stats")[-1]
    assert worst < SLOW_STEP_US
    token.token.expect_protected_key(KEY_LABEL)     # generated in the token, never leaves it (ID-3)
    record_measurement(test="connect", tls=tls, handshake_ms=handshake["ms"], steps=handshake["steps"],
                       sign_us=handshake["sign_us_last"], wire_tx=handshake["wire_tx"],
                       wire_rx=handshake["wire_rx"], wire_reads=handshake["wire_reads"],
                       max_hs_step_us=handshake["max_hs_step_us"], max_hs_state=handshake["max_hs_state"],
                       max_step_us=worst,
                       max_step_state=stats["max_step_state_all"], ciphersuite=handshake["ciphersuite"],
                       heap_idle=event(dut, "client.started")["heap_now"], heap_peak=stopped["heap_peak"],
                       heap_allocs=stopped["heap_allocs"], sizeof_client=event(dut, "client.started")["sizeof_client"])


@pytest.mark.parametrize("tls", ["1.2", "1.3"])
def test_the_handshake_arrives_a_few_bytes_at_a_time(device, proxy, cloud, tls):
    """With at most 7 bytes per socket read (TEST ONLY, --recv-chunk 7),
    every TLS record arrives over many steps. The handshake and the MQTT
    packets after it still complete, and no step waits."""
    dut = device(publish_every=300, recv_chunk=7, tls=tls)
    handshake = event(dut, "tls.handshake", timeout=10)
    assert handshake["wire_reads"] >= handshake["wire_rx"] // 7     # the chunks really were 7 bytes
    connected(dut, session_present=False)
    event(dut, "mqtt.suback")
    seq = cloud.wait_for_publish("poc/out").json()["seq"]
    event(dut, "mqtt.puback", seq=seq)
    cloud.publish("poc/in/big", b"x" * 300, qos=1)
    assert event(dut, "mqtt.received", topic="poc/in/big")["length"] == 300

    time.sleep(0.3)
    stats = dut.log_events("loop.stats")[-1]
    assert stats["max_step_us_all"] < SLOW_STEP_US
    assert not dut.log_events("conn.lost")
    record_measurement(test="chunked", tls=tls, handshake_ms=handshake["ms"],
                       steps=handshake["steps"], wire_reads=handshake["wire_reads"],
                       max_step_us=stats["max_step_us_all"],
                       max_step_state=stats["max_step_state_all"])


def test_unacknowledged_message_is_resent_with_dup(device, proxy, cloud):
    """MQTT-6 over TLS: the PUBACK is lost with the connection. After a new
    handshake the session is present, and the message is resent with DUP."""
    rule = proxy.intercept("PUBACK", sender="server")
    dut = device(publish_every=700)
    proxy.wait_for_packet("SUBSCRIBE", sender="client", timeout=10)
    held = rule.wait(timeout=10)
    packet_id = held.fields["packet_id"]
    first = cloud.wait_for_publish("poc/out").json()["seq"]
    proxy.drop_connections()

    lost = event(dut, "conn.lost")
    assert event(dut, "tls.handshake", after=lost.record.seq, timeout=10)
    connected(dut, session_present=True, after=lost.record.seq)
    resent = proxy.wait_for_packet("PUBLISH", sender="client", where={"dup": True, "packet_id": packet_id})
    assert json.loads(resent.payload)["seq"] == first
    assert event(dut, "mqtt.puback", packet_id=packet_id, seq=first, after=lost.record.seq)


def test_keep_alive_and_a_lost_pingresp(device, proxy):
    """Keep-alive over TLS: PINGREQ after an idle second; without a PINGRESP
    the connection is given up after 1 s, and made again."""
    dut = device(keep_alive=1)
    connected(dut, session_present=False)
    proxy.wait_for_packet("PINGREQ", sender="client", timeout=3)
    proxy.wait_for_packet("PINGRESP", sender="server")

    rule = proxy.intercept("PINGRESP", sender="server")
    held = rule.wait(timeout=3)
    held.drop()
    lost = event(dut, "conn.lost", timeout=3)
    assert lost["status"] == "MQTTKeepAliveTimeout"
    assert 0.9 < lost.record.mono_time - held.record.mono_time < 1.6
    connected(dut, session_present=True, after=lost.record.seq)
    assert max(s["max_step_us_all"] for s in dut.log_events("loop.stats")) < SLOW_STEP_US


def test_an_untrusted_server_is_refused_with_backoff(journal, device, proxy, broker_ca, tmp_path):
    """TLS-4: with trust anchors that don't include the server's CA, the
    handshake fails on the certificate check, and the client tries again
    after growing, randomised delays (CONN-3), without blocking."""
    wrong = tmp_path / "wrong-ca.pem"
    broker_ca.cert_pem.write_to_path(wrong)
    start = journal.last_seq
    dut = device(ca=wrong)

    failures = [event(dut, "tls.handshake_failed", timeout=10)]
    for _ in range(3):
        failures.append(event(dut, "tls.handshake_failed", after=failures[-1].record.seq, timeout=10))
    assert all(f["verify"] != 0 for f in failures)      # the certificate, not the connection
    delays = [e["delay_ms"] for e in dut.log_events("conn.lost")]
    assert all(e["reason"] == "tls_handshake_failed" for e in dut.log_events("conn.lost"))
    # backoffAlgorithm: full jitter under a cap of 250 ms, doubling up to 4 s.
    for attempt, delay in enumerate(delays[:4]):
        assert 0 <= delay <= min(250 * 2 ** (attempt + 1), 4000)
    assert proxy_handshake(journal, after=start).type == "tls.handshake_failed"
    assert max(s["max_step_us_all"] for s in dut.log_events("loop.stats")) < SLOW_STEP_US
    assert not dut.log_events("mqtt.connect_sent")



@pytest.mark.cloud_trusts_another_root
@pytest.mark.parametrize("tls", ["1.2", "1.3"])
def test_a_device_the_cloud_does_not_trust_is_refused(journal, device, proxy, tls):
    """The cloud doesn't trust the IDevID's root. The device can't tell this
    from the server's side of the handshake, and the two versions differ:
    - TLS 1.2: the server closes on the certificate, while the device still
      sends its last flight; the device sees a reset (-0x0050), not an alert.
    - TLS 1.3: the client's side of the handshake ends before the server
      checks its certificate. The device logs tls.handshake and sends CONNECT,
      and the server's fatal alert (-0x7780) arrives in place of the CONNACK.
    In both, only a CONNACK resets the backoff, so the delays keep growing."""
    start = journal.last_seq
    dut = device(tls=tls)

    losses = [event(dut, "conn.lost", timeout=10)]
    for _ in range(2):
        losses.append(event(dut, "conn.lost", after=losses[-1].record.seq, timeout=10))
    refused = proxy_handshake(journal, after=start)
    assert refused.type == "tls.handshake_failed"
    assert "certificate verify failed" in refused.attributes["error"]

    if tls == "1.2":
        failed = event(dut, "tls.handshake_failed")
        assert failed["verify"] == 0                    # the device trusted the server
        assert failed["ret"] in ("-0x0050", "-0x7780")  # reset, or the alert if it came first
        assert all(lost["reason"] == "tls_handshake_failed" for lost in losses)
    else:
        assert event(dut, "tls.handshake")["version"] == "TLSv1.3"
        assert all(lost["reason"] == "connack_read_failed" for lost in losses)
        assert event(dut, "tls.error")["ret"] == "-0x7780"   # MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE
    assert not dut.log_events("mqtt.connack")
    for attempt, lost in enumerate(losses):
        assert 0 <= lost["delay_ms"] <= min(250 * 2 ** (attempt + 1), 4000)
    assert not proxy.packets("CONNECT")                 # nothing reached the broker


@pytest.mark.parametrize("token,tls,fits", [
    pytest.param({"certificate_message": (SEND_BUFFER + over, tls == "1.3")}, tls, over == 0,
                 id=f"{tls}-{'at the limit' if over == 0 else 'one byte over'}")
    for tls in ("1.2", "1.3") for over in (0, 1)
], indirect=["token"])
def test_the_certificates_must_fit_the_send_buffer(journal, device, proxy, cloud, token, tls, fits):
    """Mbed TLS doesn't fragment the client's Certificate message, so the
    IDevID and its CA must fit MBEDTLS_SSL_OUT_CONTENT_LEN (README, finding
    7). The IDevID is padded so the message is exactly the limit, or one
    byte more: at the limit the handshake works, which checks the client's
    own count against Mbed TLS's; over it the client refuses at start, by
    name, instead of failing every handshake."""
    dut = device(tls=tls)
    if fits:
        opened = event(dut, "identity.opened", timeout=10)
        assert opened["certificate_message"] == opened["limit"] == SEND_BUFFER
        assert event(dut, "tls.handshake", timeout=10)["version"] == VERSION_NAMES[tls]
        assert event(dut, "mqtt.connack", timeout=10)["status"] == "MQTTSuccess"
    else:
        error = event(dut, "identity.error", timeout=10)
        assert error["certificate_message"] == SEND_BUFFER + 1
        assert error["limit"] == SEND_BUFFER
        dut.wait_for_exit(timeout=10, code=2)
