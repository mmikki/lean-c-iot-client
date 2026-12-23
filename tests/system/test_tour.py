"""The tour: a device's normal day, from start to stop, for a first look
(docs/quick-start.md; scripts/tour.sh draws it as a sequence diagram).

The device, iotc-ref with the registration module and configuration
reconciliation (docs/config-reconciliation.md), connects to Mosquitto over
TLS with its IDevID. The cloud is the PoC's (poc/config-reconciliation).
Then:

1. It registers: what it is, its versions, and the configuration model it
   uses, with its limits. Until the cloud has stored the registration, the
   gate holds back everything it would send (REG-8), and drops what
   arrives on the application's topics (REG-15), such as a ping sent
   too early.
2. The cloud stores it, and the device reports the state of each of its
   configuration domains: as the factory left them. Telemetry is still
   off: the device's capabilities are off until the cloud enables them
   (CFG-10).
3. The cloud wants telemetry on, every second, then every 2 s. The device
   applies each change and reports its new state. The readings are
   simulated (app/ref_io.h).
4. The cloud pings the device, and it answers with the ping's ID and its
   uptime (app/ref_commands.h). Then it switches the device's LED on.
5. The device stops: it disconnects cleanly and exits 0.

Each step is checked, so the tour also runs with the other system tests.
scripts/tour.sh --simple runs the same day in the simple configuration
model (simple/test_simple_tour.py), for comparison.
"""

from __future__ import annotations

from conftest import COMMAND, REPLY, SERIAL, TELEMETRY, ping, pong
from recon_bridge import Bridge


def test_tour(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    # The registration's first wait for the cloud at its default, 10 s; the
    # device keeps its configuration in --state-dir.
    device.start("--register", "--state-dir", tmp_path, "--io", "sim")
    device.wait_connected()

    # 1. The registration arrives, announcing the reconciliation model.
    # Until the cloud stores it, the gate holds back every publish, and
    # drops what arrives on the application's topics (REG-15): here, a
    # ping sent too early, valid as it is.
    registration = handler.registration()
    assert registration["serial"] == SERIAL
    assert registration["config"]["model"] == "recon"
    device.wait_for_log("app.subscribed", filter=COMMAND)
    cloud.publish(COMMAND, ping(1), qos=1)
    device.wait_for_log("mqtt.gated", topic_len=len(COMMAND), qos=1)
    device.expect_no_log("app.command", duration=0.5)
    cloud.expect_no_publish(REPLY, duration=0.5)

    # 2. The cloud stores it; the gate opens. The device reports each domain
    # as the factory left it, and telemetry is still off.
    handler.ack(registration["req"])
    bridge.cloud.registered(SERIAL, registration["config"])
    device.wait_for_log("app.registered")
    report = bridge.take("state")
    assert sorted(report["domains"]) == ["debug", "mqtt", "telemetry"]
    cloud.expect_no_publish(TELEMETRY, duration=1.5)

    # 3. The cloud wants telemetry every second, then every 2 s.
    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    assert bridge.take("state")["domains"]["telemetry"]["n"] == 1
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0, "temp_mc": 20000, "supply_mv": 3300}
    bridge.desire({"enabled": True, "interval_s": 2})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=2000)
    assert bridge.take("state")["domains"]["telemetry"]["n"] == 2
    cloud.wait_for_publish(TELEMETRY, timeout=5)

    # 4. A ping, and its reply. Then the LED, answered once it is on.
    cloud.publish(COMMAND, ping(2), qos=1)
    pong(cloud.wait_for_publish(REPLY), 2)
    cloud.publish(COMMAND, {"do": "led", "id": 3, "on": True}, qos=1)
    device.wait_for_log("app.led", on=True)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "led", "id": 3, "on": True}

    # 5. A clean stop.
    assert device.stop(timeout=10).code == 0
