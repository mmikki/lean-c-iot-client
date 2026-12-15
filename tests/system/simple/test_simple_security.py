"""Mosquitto's access rules in the simple configuration model (api-design.md,
section 25): a broker that refuses its c2d/{serial}/config/+ subscription
(REG-4, REG-6), and another device that tries to answer for the cloud or
configure this one through config/{domain} (REG-2, CLOUD-6). The rest of
the security tests are the reconciled model's: ../test_security.py."""

from __future__ import annotations

from tiny_test_harness.mqtt_codec import Packet

from conftest import ACL, REGISTER, SERIAL, TELEMETRY, V311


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
