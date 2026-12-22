"""The tour in the simple configuration model, for comparing it with the
reconciled one (../test_tour.py; api-design.md, section 25):
scripts/tour.sh --simple draws it as a sequence diagram.

The device, iotc-ref-simple with the registration module, connects to Mosquitto
over TLS with its IDevID. Then:

1. It registers: what it is, its versions, and the configuration it has:
   none yet. Until the cloud has stored the registration, the gate holds
   back everything it would send (REG-8), and drops what arrives on the
   application's topics (REG-15), such as a ping sent too early.
2. The cloud stores it. Telemetry is still off: the device's capabilities
   are off until the cloud enables them (CFG-10).
3. The cloud enables telemetry, a configuration domain of the
   application's own, then changes its interval; the device acknowledges
   each.
4. The cloud pings the device, and it answers with the ping's ID and its
   uptime (app/ref_commands.h).
5. The device stops: it disconnects cleanly and exits 0.

Each step is checked, so the tour also runs with the other system tests.
"""

from __future__ import annotations

from conftest import COMMAND, REPLY, SERIAL, TELEMETRY, ping, pong


def test_tour(device, link, handler, cloud):
    # The registration's first wait for the cloud at its default, 10 s.
    device.start("--register")
    device.wait_connected()

    # 1. The registration arrives. Until the cloud stores it, the gate holds
    # back every publish, and drops what arrives on the application's
    # topics (REG-15): here, a ping sent too early, valid as it is.
    registration = handler.registration()
    assert registration["serial"] == SERIAL
    assert registration["config"]["telemetry"] == "0"  # none from the cloud: off (CFG-10)
    device.wait_for_log("app.subscribed", filter=COMMAND)
    cloud.publish(COMMAND, ping(1), qos=1)
    device.wait_for_log("mqtt.gated", topic_len=len(COMMAND), qos=1)
    device.expect_no_log("app.command", duration=0.5)
    cloud.expect_no_publish(REPLY, duration=0.5)

    # 2. The cloud stores it; the gate opens, but telemetry is still off.
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    cloud.expect_no_publish(TELEMETRY, duration=1.5)

    # 3. The cloud enables telemetry, every second, then changes it to 2 s.
    handler.enable_telemetry(interval_s=1, version="1")
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()
    handler.configure("telemetry", "2", {"enabled": True, "interval_s": 2})
    assert handler.config_ack("telemetry")["result"] == "applied"
    device.wait_for_log("app.config", domain="telemetry", version="2", every_ms=2000)
    cloud.wait_for_publish(TELEMETRY, timeout=5)

    # 4. A ping, and its reply.
    cloud.publish(COMMAND, ping(2), qos=1)
    pong(cloud.wait_for_publish(REPLY), 2)

    # 5. A clean stop.
    assert device.stop(timeout=10).code == 0
