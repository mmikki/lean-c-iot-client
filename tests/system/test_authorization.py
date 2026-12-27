"""Limited until released (cloud guide, sections 2 and 5; CLOUD-7;
api-design.md, section 32): the broker lets a device it hasn't released
register, report its configuration and take configuration and
maintenance, and nothing else, whatever the device does; released, it
may use its whole namespace, and the change applies to the connection
already up. A kick, which comes with such changes, is retried at once;
a device deauthorized while connected is refused at its next CONNACK,
waits, and comes back when let in again."""

from __future__ import annotations

import time

import pytest
from conftest import (
    BACKOFF_BASE_MS, BROKER, COMMAND, MAINT, RECONCILING, REFUSED_MS, REPLY, SERIAL, TELEMETRY, V311, logged,
    ping, pong,
)  # fmt: skip
from recon_bridge import Bridge
from tiny_test_harness.mqtt_codec import Packet


@pytest.mark.emqx
def test_a_device_is_limited_until_released(device, link, policy, handler, cloud, journal, tmp_path):
    """Held, a new device registers, reconciles and takes maintenance under
    the limited policy. Answered stored before the broker has released it,
    as a cloud's mistake would leave it, the device publishes, and the
    broker lets none of it through. Released, the same connection carries
    its telemetry and its commands; limited again, it carries them no
    more."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    registration = handler.registration()
    bridge.cloud.registered(SERIAL, registration["config"])
    # The right to subscribe is kept: no subscription is refused.
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    device.wait_for_log("app.subscribed", filter=MAINT, ok=True)

    handler.ack(registration["req"], "hold", "new device")
    device.wait_for_log("app.registration_held", reason="new device")
    assert bridge.take("state")["full"] is True
    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    mark = journal.last_seq
    cloud.publish(MAINT, {"op": "update", "version": "1.2.1"}, qos=1)
    logged(journal, "app.maintenance", mark, topic=MAINT)

    handler.ack(registration["req"])  # stored, but not released at the broker
    device.wait_for_log("app.registered")
    mark = journal.last_seq
    cloud.publish(COMMAND, ping("early"), qos=1)  # Mosquitto doesn't deliver it; EMQX does, and drops the reply
    cloud.expect_no_publish(TELEMETRY, duration=2.5)
    cloud.expect_no_publish(REPLY, duration=0.1)
    if not V311:  # with 3.1.1 the broker drops it unseen
        logged(journal, "mqtt.refused", mark, operation="publish", reason_code=0x87)

    policy.release()
    cloud.wait_for_publish(TELEMETRY)
    cloud.publish(COMMAND, ping("now"), qos=1)
    pong(cloud.wait_for_publish(REPLY), "now")

    policy.hold()  # narrowed again, on the live connection
    time.sleep(0.3)  # what was already on its way
    mark = journal.last_seq
    time.sleep(2.5)  # two telemetry intervals
    assert not [r for r in journal.records(mark) if r.channel == "cloud" and r.type == "mqtt.publish"
                and r.attributes.get("topic") == TELEMETRY]  # fmt: skip
    assert not device.log_events("conn.failed")  # one connection throughout


@pytest.mark.emqx
def test_a_limited_device_may_say_how_it_is(policy, cloud, other_device):
    """The health report passes the limited policy, for the device's own
    topic only (HLT-8). No device sends it yet: another MQTT client with an
    IDevID stands in."""
    other_device.publish("d2c/SN-0002/telemetry", {"seq": 0})
    other_device.publish(f"d2c/{SERIAL}/health", {"v": 1})
    other_device.publish("d2c/SN-0002/health/more", {"v": 1})
    other_device.publish("d2c/SN-0002/health", {"v": 1})
    assert cloud.wait_for_publish("d2c/SN-0002/health").json() == {"v": 1}
    for topic in ("d2c/SN-0002/telemetry", f"d2c/{SERIAL}/health", "d2c/SN-0002/health/more"):
        cloud.expect_no_publish(topic, duration=0.2)  # sent before it, on the same connection


@pytest.mark.emqx
def test_a_kick_is_retried_at_once_and_a_refusal_after_it_waits(device, link, mqtt_proxy, journal):
    """The cloud ends the connection when it changes the device's
    authorization (cloud guide, section 5): MQTT 5's DISCONNECT for an
    administrative action, or, with 3.1.1, a close. The device comes back at
    its normal backoff. Deauthorized, its next CONNACK refuses it, and it
    waits the refused delay from there; let in again, it connects."""
    device.start()
    device.wait_connected()

    deauthorized = mqtt_proxy.intercept("CONNACK", sender="server")
    mark = journal.last_seq
    if V311:
        mqtt_proxy.drop_connections()
    else:
        mqtt_proxy.inject(Packet("DISCONNECT", {"reason_code": 0x98}))
    kicked = logged(journal, "conn.failed", mark).attributes
    if not V311:
        assert (kicked.get("reason"), kicked.get("reason_code")) == ("server_disconnect", 0x98)
    assert kicked.get("delay_ms") <= BACKOFF_BASE_MS
    assert not kicked.get("refusals")

    deauthorized.wait().replace(Packet("CONNACK", {"session_present": False, "reason_code": 5 if V311 else 0x87}))
    failed = device.wait_for_log("conn.failed", reason="connack_refused")
    assert failed.get("refusals") == 1
    assert REFUSED_MS / 2 <= failed.get("delay_ms") <= REFUSED_MS
    device.wait_connected()  # authorized again: the next CONNACK goes through


@pytest.mark.emqx
@pytest.mark.skipif(BROKER != "emqx", reason="EMQX's own kick")
def test_emqx_s_kick_is_retried_at_once(device, link, broker, journal):
    """`emqx ctl clients kick`, as an operator ends a connection."""
    device.start()
    device.wait_connected()
    mark = journal.last_seq
    broker.kick(SERIAL)
    kicked = logged(journal, "conn.failed", mark, timeout=10).attributes
    if not V311:
        assert (kicked.get("reason"), kicked.get("reason_code")) == ("server_disconnect", 0x98)
    assert kicked.get("delay_ms") <= BACKOFF_BASE_MS
    assert not kicked.get("refusals")
    device.wait_connected()
