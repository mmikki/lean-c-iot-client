"""The tour: a device's normal day, from start to stop, for a first look
(docs/quick-start.md; scripts/tour.sh draws it as a sequence diagram).

The device, iotc-ref with the registration module, connects to Mosquitto
over TLS with its IDevID. Then:

1. It registers: what it is, its versions, and the configuration it has:
   none yet. Until the cloud has stored the registration, the gate holds
   back everything it would send (REG-8), such as a command's reply.
2. The cloud stores it. Telemetry is still off: the device's capabilities
   are off until the cloud enables them (CFG-10).
3. The cloud enables telemetry, a configuration domain of the
   application's own, then changes its interval; the device acknowledges
   each.
4. The cloud sends a command, and the device answers it.
5. The device stops: it disconnects cleanly and exits 0.

Each step is checked, so the tour also runs with the other system tests.
"""

from __future__ import annotations

import pytest

from conftest import COMMAND, REPLY, SERIAL, TELEMETRY


pytestmark = pytest.mark.simple  # until the tour is reconciled (25e)


def test_tour(device, link, handler, cloud):
    # The registration's first wait for the cloud at its default, 10 s.
    device.start("--register")
    device.wait_connected()

    # 1. The registration arrives. Until the cloud stores it, the gate holds
    # back every publish: here, the reply to a command sent too early.
    registration = handler.registration()
    assert registration["serial"] == SERIAL
    assert registration["config"]["telemetry"] == "0"  # none from the cloud: off (CFG-10)
    device.wait_for_log("app.subscribed", filter=COMMAND)
    cloud.publish(COMMAND, {"do": "early"}, qos=1)
    device.wait_for_log("app.not_published", topic=REPLY, why="IOTC_E_GATED")
    cloud.expect_no_publish(REPLY, duration=1)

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

    # 4. A command, and its reply.
    cloud.publish(COMMAND, {"do": "ping"}, qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "ping"}

    # 5. A clean stop.
    assert device.stop(timeout=10).code == 0
