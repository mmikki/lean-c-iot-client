"""PoC-2: coreMQTT in a strict event loop (requirements, section 6), with
coreMQTT 5.0.2 (MQTT 5, the default) and 2.3.1 (MQTT 3.1.1). Each test runs
against both builds, unless it is for MQTT 5 only.

The device (src/) sends CONNECT and reads CONNACK as steps of its state
machine, then lets MQTT_Connect() finish the connection without waiting
(src/mqtt_conn.h). These tests check, against Mosquitto through
tiny-test-harness's MQTT proxy, that:
- it connects with MQTT 3.1.1, publishes and subscribes (question 1);
- nothing waits: not for CONNACK, not for the rest of a packet, not for a
  PINGRESP (question 2);
- an unacknowledged QoS 1 message is resent with DUP to a persistent
  session, and the client subscribes again when the session is gone
  (question 3, MQTT-6);
- with MQTT 5, the client reports the server's reason codes.
"""

from __future__ import annotations

import json
import time

import pytest
from tiny_test_harness.mqtt_codec import Packet

from conftest import CLIENT_ID, event, record_measurement

NOT_AUTHORIZED = 0x87
SESSION_TAKEN_OVER = 0x8E

SLOW_STEP_US = 50_000   # a step this long would be a wait, even in a busy container


def connected(dut, proxy, *, session_present: bool, after: int = 0):
    connack = event(dut, "mqtt.connack", after=after)
    assert connack["status"] == "MQTTSuccess"
    assert connack["session_present"] is session_present
    return connack


def test_connects_publishes_and_receives(device, proxy, cloud, mqtt_version):
    dut = device(publish_every=300)

    connect = proxy.wait_for_packet("CONNECT", sender="client")
    assert connect["client_id"] == CLIENT_ID
    assert connect["clean_start"] is False          # a persistent session
    assert connect.violations == []
    if mqtt_version == "5":
        assert connect["protocol_level"] == 5
        # Without a session expiry, an MQTT 5 session ends with the connection.
        assert connect["properties"]["session_expiry_interval"] == 3600
        assert connect["properties"]["maximum_packet_size"] == 1024
    else:
        assert connect["protocol_level"] == 4      # MQTT 3.1.1 (MQTT-1)
    connected(dut, proxy, session_present=False)

    proxy.wait_for_packet("SUBSCRIBE", sender="client")
    assert event(dut, "mqtt.suback")["granted"] == 1

    message = cloud.wait_for_publish("poc/out")
    assert message.qos == 1
    seq = message.json()["seq"]
    assert event(dut, "mqtt.puback", seq=seq)

    cloud.publish("poc/in/greeting", b"hello", qos=1)
    received = event(dut, "mqtt.received", topic="poc/in/greeting")
    assert received["payload"] == "hello"
    assert received["qos"] == 1
    proxy.wait_for_packet("PUBACK", sender="client")   # coreMQTT acknowledged it

    dut.stop()
    proxy.wait_for_packet("DISCONNECT", sender="client")
    worst = event(dut, "client.stopped")["max_step_us"]
    record_measurement(test="connect", mqtt=mqtt_version, max_step_us=worst)
    assert worst < SLOW_STEP_US


def test_the_loop_runs_while_connack_is_held(device, proxy, mqtt_version):
    """CONNACK is a step (D-14): while it is held back, the loop keeps
    running, and no step waits for it."""
    rule = proxy.intercept("CONNACK", sender="server")
    dut = device()
    held = rule.wait()
    hold_from = held.record.seq
    time.sleep(1.5)
    held.forward()
    connack = connected(dut, proxy, session_present=False)

    during = [s for s in dut.log_events("loop.stats")
              if hold_from < s.record.seq < connack.record.seq]
    assert len(during) >= 5                       # every 200 ms
    assert all(s["state"] == "mqtt_connecting" for s in during)
    assert max(s["max_step_us"] for s in during) < SLOW_STEP_US
    assert connack["ms"] >= 1400                  # it did wait for CONNACK, in the loop
    record_measurement(test="connack_held", mqtt=mqtt_version, connack_ms=connack["ms"],
                       max_step_us=max(s["max_step_us"] for s in during))


def test_packets_split_over_many_steps(device, proxy, cloud, mqtt_version):
    """With one byte per read (TEST ONLY, --recv-chunk 1), every packet
    arrives over many steps: CONNACK, SUBACK, PUBACK and a 300-byte PUBLISH.
    MQTT_ProcessLoop() returns MQTTNeedMoreBytes and never waits."""
    dut = device(publish_every=300, recv_chunk=1)
    connected(dut, proxy, session_present=False)
    event(dut, "mqtt.suback")
    seq = cloud.wait_for_publish("poc/out").json()["seq"]
    event(dut, "mqtt.puback", seq=seq)

    payload = "x" * 300
    cloud.publish("poc/in/big", payload.encode(), qos=1)
    received = event(dut, "mqtt.received", topic="poc/in/big")
    assert received["length"] == 300

    time.sleep(0.3)
    stats = dut.log_events("loop.stats")[-1]
    assert stats["partial_packet_steps"] > 300     # at least one per byte of the PUBLISH
    assert stats["max_step_us_all"] < SLOW_STEP_US
    assert not dut.log_events("conn.lost")
    record_measurement(test="split", mqtt=mqtt_version, partial_packet_steps=stats["partial_packet_steps"],
                       max_step_us=stats["max_step_us_all"])


def test_unacknowledged_message_is_resent_with_dup(device, proxy, cloud):
    """MQTT-6, persistent session: the broker's PUBACK is lost with the
    connection. After the reconnect the session is present, the message is
    resent with DUP and the same packet ID, and the client does not
    subscribe again."""
    rule = proxy.intercept("PUBACK", sender="server")
    dut = device(publish_every=700)
    proxy.wait_for_packet("SUBSCRIBE", sender="client")
    held = rule.wait()
    packet_id = held.fields["packet_id"]
    first = cloud.wait_for_publish("poc/out").json()["seq"]
    proxy.drop_connections()   # the held PUBACK is lost with it

    lost = event(dut, "conn.lost")
    connected(dut, proxy, session_present=True, after=lost.record.seq)
    resent = proxy.wait_for_packet("PUBLISH", sender="client",
                                   where={"dup": True, "packet_id": packet_id})
    assert json.loads(resent.payload)["seq"] == first
    assert event(dut, "mqtt.resent", packet_id=packet_id, seq=first)
    assert event(dut, "mqtt.puback", packet_id=packet_id, seq=first, after=lost.record.seq)
    # The broker kept the subscription.
    proxy.expect_no_packet("SUBSCRIBE", sender="client", duration=1.0)
    # At least once: the cloud gets the message twice.
    assert cloud.wait_for_publish("poc/out").json()["seq"] == first


def test_subscribes_again_when_the_session_is_gone(device, proxy, broker, cloud):
    """MQTT-6, lost session: the broker restarts without its sessions. The
    client subscribes again, and publishes the unacknowledged message again
    as a new one."""
    rule = proxy.intercept("PUBACK", sender="server")
    dut = device(publish_every=700)
    proxy.wait_for_packet("SUBSCRIBE", sender="client")
    held = rule.wait()
    seq = cloud.wait_for_publish("poc/out").json()["seq"]

    broker.restart()   # the held PUBACK is lost with the connection

    lost = event(dut, "conn.lost", after=held.record.seq)
    connected(dut, proxy, session_present=False, after=lost.record.seq)
    assert event(dut, "mqtt.republish", seq=seq, old_packet_id=held.fields["packet_id"])
    proxy.wait_for_packet("SUBSCRIBE", sender="client")
    assert event(dut, "mqtt.suback", after=lost.record.seq)["granted"] == 1
    assert event(dut, "mqtt.puback", seq=seq, after=lost.record.seq)

    cloud.publish("poc/in/after-restart", b"again", qos=1)
    assert event(dut, "mqtt.received", topic="poc/in/after-restart")["payload"] == "again"


def test_keep_alive_and_a_lost_pingresp(device, proxy, mqtt_version):
    """Keep-alive runs on the loop's deadlines: PINGREQ after an idle
    second, and without a PINGRESP the connection is given up after
    MQTT_PINGRESP_TIMEOUT_MS (1 s here), then made again."""
    dut = device(keep_alive=1)
    connack = connected(dut, proxy, session_present=False)
    ping = proxy.wait_for_packet("PINGREQ", sender="client", timeout=3)
    proxy.wait_for_packet("PINGRESP", sender="server")

    rule = proxy.intercept("PINGRESP", sender="server")
    held = rule.wait(timeout=3)
    held.drop()
    lost = event(dut, "conn.lost", timeout=3)
    assert lost["status"] == "MQTTKeepAliveTimeout"
    waited = lost.record.mono_time - held.record.mono_time
    assert 0.9 < waited < 1.6
    connected(dut, proxy, session_present=True, after=lost.record.seq)
    assert max(s["max_step_us_all"] for s in dut.log_events("loop.stats")) < SLOW_STEP_US
    record_measurement(test="keep_alive", mqtt=mqtt_version, pingresp_timeout_s=round(waited, 3),
                       first_ping_after_connack_s=round(ping.record.mono_time - connack.record.mono_time, 3))


@pytest.mark.parametrize("mqtt_version", ["3"])
def test_a_message_larger_than_the_buffer_mqtt3(device, proxy, cloud):
    """MQTT-8 with 3.1.1: coreMQTT discards a packet larger than its buffer.
    Here the whole packet has arrived when it does, so the connection stays
    up."""
    dut = device(buffer=256)
    connected(dut, proxy, session_present=False)
    event(dut, "mqtt.suback")
    cloud.publish("poc/in/too-big", b"y" * 1000, qos=0)
    cloud.publish("poc/in/small", b"fits", qos=0)
    assert event(dut, "mqtt.received", topic="poc/in/small")["payload"] == "fits"
    assert event(dut, "coremqtt.error", where=lambda f: "Dumped packet" in f["message"])
    assert not dut.log_events("conn.lost")
    assert not [e for e in dut.log_events("mqtt.received") if e["topic"] == "poc/in/too-big"]


@pytest.mark.parametrize("mqtt_version", ["5"])
def test_a_message_larger_than_the_buffer_mqtt5(device, proxy, cloud):
    """MQTT-8 with MQTT 5: the client's CONNECT says how large a packet it
    takes, so the broker never sends the large message at all."""
    dut = device(buffer=256)
    connected(dut, proxy, session_present=False)
    event(dut, "mqtt.suback")
    cloud.publish("poc/in/too-big", b"y" * 1000, qos=0)
    cloud.publish("poc/in/small", b"fits", qos=0)
    assert event(dut, "mqtt.received", topic="poc/in/small")["payload"] == "fits"
    assert not [p for p in proxy.packets("PUBLISH", sender="server") if p["topic"] == "poc/in/too-big"]
    assert not dut.log_events("coremqtt.error")
    assert not dut.log_events("conn.lost")


@pytest.mark.parametrize("mqtt_version", ["5"])
def test_a_refused_connect_says_why(device, proxy):
    """MQTT 5: CONNACK carries a reason code, here "not authorized" (put in
    by the proxy). The client reports it, backs off and tries again. The
    broker itself had accepted the first connection, so on the second the
    session is present."""
    rule = proxy.intercept("CONNACK", sender="server")
    dut = device()
    rule.wait().replace(Packet("CONNACK", {"session_present": False, "reason_code": NOT_AUTHORIZED}))
    refused = event(dut, "mqtt.connack")
    assert refused["reason_code"] == NOT_AUTHORIZED
    assert refused["status"] == "MQTTServerRefused"
    lost = event(dut, "conn.lost", reason="connect_refused")
    connected(dut, proxy, session_present=True, after=lost.record.seq)


@pytest.mark.parametrize("mqtt_version", ["5"])
@pytest.mark.parametrize("properties,size", [({}, 6), ({"reason_string": "topic not allowed"}, 26)],
                         ids=["empty", "reason_string"])
def test_a_refused_publish_says_why(device, proxy, cloud, properties, size):
    """MQTT 5: PUBACK carries a reason code, and may carry a reason string. A
    message the broker refuses ("not authorized", put in by the proxy) is
    reported to the application, not resent. coreMQTT 5.0.2 rejects a PUBACK
    with any property list, even an empty one, unless the client asks for
    problem information (UP-1), and leaves its reason string unreadable
    (UP-3)."""
    rule = proxy.intercept("PUBACK", sender="server")
    dut = device(publish_every=300)
    held = rule.wait()
    packet_id = held.fields["packet_id"]
    held.replace(Packet("PUBACK", {"packet_id": packet_id, "reason_code": NOT_AUTHORIZED,
                                   "properties": properties}))
    sent = proxy.wait_for_packet("PUBACK", sender="server", where={"reason_code": NOT_AUTHORIZED})
    assert sent.record.attributes["size"] == size   # ID, reason code, property list
    puback = event(dut, "mqtt.puback", packet_id=packet_id)
    assert puback["reason_code"] == NOT_AUTHORIZED
    assert puback["reason"] == properties.get("reason_string")
    assert event(dut, "app.publish_failed", seq=puback["seq"])["reason_code"] == NOT_AUTHORIZED
    assert not dut.log_events("conn.lost")


@pytest.mark.parametrize("mqtt_version", ["5"])
def test_a_disconnect_from_the_server_says_why(device, proxy):
    """MQTT 5: the server can close the connection with a reason code and a
    reason string, here "session taken over" (sent by the proxy). The client
    reports both and connects again to its session."""
    dut = device()
    connected(dut, proxy, session_present=False)
    event(dut, "mqtt.suback")
    proxy.inject(Packet("DISCONNECT", {"reason_code": SESSION_TAKEN_OVER,
                                       "properties": {"reason_string": "another device took over"}}),
                 to="client")
    disconnect = event(dut, "mqtt.server_disconnect")
    assert disconnect["reason_code"] == SESSION_TAKEN_OVER
    assert disconnect["reason"] == "another device took over"
    lost = event(dut, "conn.lost", reason="server_disconnect")
    connected(dut, proxy, session_present=True, after=lost.record.seq)
