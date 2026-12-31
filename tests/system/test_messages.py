"""Messages both ways, refusals, what a session keeps across connections,
the keep-alive, the will, and stopping (MQTT-1, MQTT-3 to MQTT-6, MQTT-9,
CONN-2, CONN-6, CONN-9, API-5)."""

from __future__ import annotations

import time

import pytest

from conftest import BROKER, COMMAND, MAINT, REPLY, TELEMETRY, V311, ping, pong
from tiny_test_harness.mqtt_codec import Packet


@pytest.mark.emqx
def test_publishes_telemetry_and_answers_commands(device, link, broker, cloud):
    device.start("--publish-every", 200)
    device.wait_for_log("app.subscribed", ok=True, granted_qos=1)

    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 1}
    cloud.publish(COMMAND, ping(1), qos=1)
    pong(cloud.wait_for_publish(REPLY), 1)
    device.wait_for_log("app.command", topic=COMMAND, qos=1, dup=False, command="ping")
    device.wait_for_log("app.published", result=1)

    # A device says no to what it doesn't know or can't read, rather than
    # echo it (app/ref_commands.h).
    cloud.publish(COMMAND, {"do": "reboot", "id": 2}, qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "reboot", "id": 2, "error": "unknown"}
    cloud.publish(COMMAND, b"not json", qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"error": "malformed"}
    device.wait_for_log("app.command", command="malformed")


def test_a_refused_subscription_is_reported(device, link, mqtt_proxy):
    refused = 0x80 if V311 else 0x87  # failure; not authorised
    rule = mqtt_proxy.intercept("SUBACK", sender="server")
    device.start()

    held = rule.wait()
    held.replace(Packet("SUBACK", {"packet_id": held.fields["packet_id"], "reason_codes": [refused]}))
    device.wait_for_log("app.subscribed", ok=False, why=0, reason_code=refused)   # the server's word, not the client's
    device.wait_for_log("mqtt.refused", operation="subscribe", reason_code=refused)
    device.expect_no_log("conn.failed", duration=0.5)  # a refusal, not a broken connection


@pytest.mark.emqx
@pytest.mark.emqx
def test_a_publish_to_another_devices_topic_is_refused_by_the_rules(device, link, broker, cloud):
    """MQTT 5's PUBACK says so, and the client reports the refusal (CONN-9);
    MQTT 3.1.1's has no reason code, so there the server drops it unseen."""
    device.start("--publish-every", 60000, "--qos", 1, "--telemetry-serial", "SN-9999")
    if not V311:
        device.wait_for_log("app.published", result=2, reason_code=0x87)
        device.wait_for_log("mqtt.refused", operation="publish", reason_code=0x87)
    cloud.expect_no_publish("d2c/SN-9999/telemetry", duration=1)
    device.expect_no_log("conn.failed", duration=0.1)  # a refusal, not a broken connection


@pytest.mark.emqx
def test_a_subscription_to_another_devices_topic_gets_nothing(device, link, broker, cloud):
    """EMQX refuses the filter itself, and the client reports the refusal
    (CONN-9); Mosquitto grants it, and its rule ("pattern read") keeps
    every message on it from the device."""
    refused = 0x80 if V311 else 0x87  # failure; not authorised
    device.start("--command-serial", "SN-9999")
    subscribed = device.wait_for_log("app.subscribed", filter="c2d/SN-9999/cmd")
    if BROKER == "emqx":
        assert (subscribed.get("ok"), subscribed.get("reason_code")) == (False, refused)
        device.wait_for_log("mqtt.refused", operation="subscribe", reason_code=refused)
    else:
        assert subscribed.get("ok") is True
    cloud.publish("c2d/SN-9999/cmd", ping(4), qos=1)
    device.expect_no_log("app.command", duration=1)
    device.expect_no_log("conn.failed", duration=0.1)


@pytest.mark.emqx
def test_commands_arrive_again_after_the_server_restarts(device, link, broker, cloud, journal):
    """Mosquitto keeps the device's session across its restart; EMQX keeps
    sessions in memory, so there the device finds none and subscribes
    again by itself (MQTT-6). A command sent before the server has the
    subscription again would be lost: the device says when it has it,
    `mqtt.resubscribed` (cloud-interop.md, question 10). Either way,
    commands arrive."""
    device.start()
    device.wait_for_log("app.subscribed", ok=True)
    stopped = broker.stop().seq
    broker.start()
    session = device.wait_for_log("mqtt.session", timeout=10)
    if BROKER == "emqx":
        assert session.get("session_present") is False
        device.wait_for_log("mqtt.resubscribed", subs=2)  # commands and maintenance
    else:
        assert session.get("session_present") is True
        device.expect_no_log("mqtt.resubscribed", duration=0.1)
    assert journal.wait(lambda r: r.channel == "cloud" and r.type == "mqtt.subscribed", after=stopped, timeout=10)
    cloud.publish(COMMAND, ping(2), qos=1)
    pong(cloud.wait_for_publish(REPLY), 2)


@pytest.mark.emqx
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


@pytest.mark.emqx
def test_the_will_is_published_when_the_device_is_killed(device, link, cloud):
    device.start("--will", STATUS, "--publish-every", 60000)
    device.wait_connected()
    device.kill()
    message = cloud.wait_for_publish(STATUS)
    assert message.payload == b"offline" and message.qos == 1 and not message.retain


@pytest.mark.emqx
def test_a_clean_stop_sends_no_will(device, link, cloud):
    """The device stops when the server has answered everything. Before that,
    Mosquitto can fail to write an answer to the closed connection, and send
    the will, before it reads the device's DISCONNECT."""
    device.start("--will", STATUS, "--publish-every", 60000)
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    device.wait_for_log("app.subscribed", filter=MAINT, ok=True)
    device.wait_for_log("app.published", result=1)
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
    cloud.publish(COMMAND, ping(3), qos=1)
    pong(cloud.wait_for_publish(REPLY), 3)
    assert not device.log_events("conn.failed")


@pytest.mark.emqx
@pytest.mark.skipif(not V311, reason="MQTT 5's brokers discard them, and count them as under way: cloud-interop.md, 2")
def test_commands_too_large_dont_keep_out_the_ones_after_them(device, link, broker, cloud):
    """MQTT-8 with a real server, which keeps each message until its PUBACK,
    and has places for only so many (Mosquitto 20, EMQX 32)."""
    device.start("--publish-every", 60000)
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    for _ in range(40):
        cloud.publish(COMMAND, b"x" * 3000, qos=1)
    cloud.publish(COMMAND, ping("after"), qos=1)
    pong(cloud.wait_for_publish(REPLY, timeout=10), "after")
    assert len(device.log_events("mqtt.dropped")) == 40
    assert not device.log_events("conn.failed")


@pytest.mark.emqx
def test_an_application_that_publishes_without_end_is_stopped_by_the_client(device, link, broker, cloud):
    """The limit (MQTT-12): 60 messages at once and then one a second, of 50 a
    second. The connection stays up, and what the cloud sends still arrives."""
    device.start("--publish-every", 20, "--qos", 0, "--publish-limit", 1)
    device.wait_for_log("app.subscribed", filter=COMMAND)
    device.wait_for_log("app.not_published", topic=TELEMETRY, why="IOTC_E_RATE", timeout=10)
    device.wait_for_log("mqtt.over_limit")
    began = time.monotonic()
    cloud.publish(COMMAND, ping(1), qos=1)
    device.wait_for_log("app.command", topic=COMMAND, command="ping")
    device.expect_no_log("mqtt.over_limit", duration=5)   # once, not for each message
    device.expect_no_log("conn.failed", duration=0.1)

    arrived = [cloud.wait_for_publish(TELEMETRY).json()["seq"] for _ in range(60)]
    assert arrived == list(range(60))
    cloud.wait_for_publish(TELEMETRY)                     # it goes on, slowly
    while time.monotonic() - began < 8:
        try:
            arrived.append(cloud.wait_for_publish(TELEMETRY, timeout=0.5).json()["seq"])
        except AssertionError:
            continue
    assert len(arrived) <= 60 + 12
