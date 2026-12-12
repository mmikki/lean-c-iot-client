"""Messages both ways, refusals, what a session keeps across connections,
the keep-alive, the will, and stopping (MQTT-1, MQTT-3 to MQTT-6, MQTT-9,
CONN-2, CONN-6, CONN-9, API-5)."""

from __future__ import annotations

from conftest import COMMAND, REPLY, TELEMETRY, V311
from tiny_test_harness.mqtt_codec import Packet


def test_publishes_telemetry_and_answers_commands(device, link, broker, cloud):
    device.start("--publish-every", 200)
    device.wait_for_log("app.subscribed", ok=True, granted_qos=1)

    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 1}
    cloud.publish(COMMAND, {"do": "ping"}, qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "ping"}
    device.wait_for_log("app.command", topic=COMMAND, qos=1, dup=False)
    device.wait_for_log("app.published", result=1)


def test_a_refused_subscription_is_reported(device, link, mqtt_proxy):
    refused = 0x80 if V311 else 0x87  # failure; not authorised
    rule = mqtt_proxy.intercept("SUBACK", sender="server")
    device.start()

    held = rule.wait()
    held.replace(Packet("SUBACK", {"packet_id": held.fields["packet_id"], "reason_codes": [refused]}))
    device.wait_for_log("app.subscribed", ok=False, reason_code=refused)
    device.wait_for_log("mqtt.refused", operation="subscribe", reason_code=refused)
    device.expect_no_log("conn.failed", duration=0.5)  # a refusal, not a broken connection


def test_resends_with_dup_after_a_lost_puback(device, link, mqtt_proxy, cloud):
    rule = mqtt_proxy.intercept("PUBACK", sender="server")
    device.start("--publish-every", 60000)  # one message, at once

    lost = rule.wait()
    packet_id = lost.fields["packet_id"]
    lost.drop()
    mqtt_proxy.drop_connections()

    resent = mqtt_proxy.wait_for_packet("PUBLISH", sender="client", where={"packet_id": packet_id, "dup": True},
                                        timeout=10)  # fmt: skip
    assert resent.fields["topic"] == TELEMETRY
    assert resent.fields["qos"] == 1
    device.wait_for_log("mqtt.session", session_present=True, resend=1)
    device.wait_for_log("app.published", result=1)
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}  # at least once


def test_a_lost_pingresp_ends_the_connection(device, link, mqtt_proxy):
    # Keep-alive 5 s: coreMQTT gives up 5 s after its PINGREQ, before the
    # broker's 1.5 times the keep-alive without a packet ends it first.
    rule = mqtt_proxy.intercept("PINGRESP", sender="server")
    device.start("--keep-alive", 5)
    device.wait_connected()

    rule.wait(timeout=10).drop()
    failed = device.wait_for_log("conn.failed", reason="ping_timeout", timeout=10)
    assert failed.get("state") == "connected"
    device.wait_connected()


def test_sigterm_disconnects_and_exits_cleanly(device, link, mqtt_proxy):
    device.start()
    device.wait_connected()

    assert device.stop().code == 0
    disconnect = mqtt_proxy.wait_for_packet("DISCONNECT", sender="client")
    assert not disconnect.violations
    device.wait_for_log("conn.closed", detail="disconnect")
    stopped = device.wait_for_log("app.stopped")
    assert stopped.get("connects") == 1
    assert stopped.get("state") == 0


# --- The will (MQTT-9) ---------------------------------------------------------------

STATUS = TELEMETRY.rsplit("/", 1)[0] + "/status"


def test_the_will_is_published_when_the_device_is_killed(device, link, cloud):
    device.start("--will", STATUS, "--publish-every", 60000)
    device.wait_connected()
    device.kill()
    message = cloud.wait_for_publish(STATUS)
    assert message.payload == b"offline" and message.qos == 1 and not message.retain


def test_a_clean_stop_sends_no_will(device, link, cloud):
    device.start("--will", STATUS, "--publish-every", 60000)
    device.wait_connected()
    device.stop()
    cloud.expect_no_publish(STATUS, duration=2)


def test_a_full_tls_record_too_large_for_the_buffer_is_dropped_on_the_same_connection(device, link, mqtt_proxy, cloud):
    """MQTT-8 with the largest record TLS has, 16 KiB: Mbed TLS decrypts it
    in its pool, then the client drops the message. With PSA's buffer
    copies, the pool ran out and the connection failed again and again
    (R-18). A server that ignores the device's Maximum Packet Size sends it."""
    device.start()
    device.wait_for_log("app.subscribed", ok=True)
    mqtt_proxy.inject(Packet("PUBLISH", {"topic": COMMAND, "payload": b"x" * (16384 - 64)}))
    device.wait_for_log("mqtt.dropped", timeout=10)
    cloud.publish(COMMAND, {"do": "ping"}, qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "ping"}
    assert not device.log_events("conn.failed")
