"""The health report (docs/health-report.md; api-design.md, section 48):
iotc-ref --health, against the broker with the test-broker's access rules.
The first report goes within a random minute after the device may tell, so
these tests wait up to that long. When reports go is the unit tests'
(tests/unit/test_health.c), on a clock of their own."""

from __future__ import annotations

import pytest
from cloud import REJECTED
from conftest import RECONCILING, SERIAL, TELEMETRY
from recon_bridge import Bridge

HEALTH = f"d2c/{SERIAL}/health"
FIRST_S = 60 + 10


def report(cloud, handler) -> dict:
    message = cloud.wait_for_publish(HEALTH, FIRST_S)
    assert message.qos == 1
    return handler.check("health.schema.json", message.json())


@pytest.mark.emqx
def test_a_registered_device_tells_how_it_is(device, link, handler, cloud, tmp_path):
    """Nothing before the registration is stored. Then the client's own
    counts, the telemetry as its work, and the sensor that failed."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    cloud.wait_for_publish(TELEMETRY)
    assert device.stop().code == 0

    # Telemetry is due from the start now, and its readings are taken before
    # the registration's answer: the report may go right after that.
    device.start("--register", "--reg-ack-timeout", 20000, "--state-dir", tmp_path, "--io", "sim",
                 "--io-fail-every", 2, "--health")  # fmt: skip
    registration = handler.registration()
    cloud.expect_no_publish(HEALTH, duration=3.5)
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    told = report(cloud, handler)
    assert told["interval_s"] == 3600
    assert told["client"]["connects"] == 1 and told["client"]["ended"] == {}
    assert told["client"]["published"] >= 1
    assert 0 < told["app"]["done"] < told["app"]["expected"]
    assert [p["code"] for p in told["problems"]] == ["sensor_read"]
    device.wait_for_log("health.sent")
    assert "platform" not in told   # Linux gives nothing (HLT-9)


@pytest.mark.emqx
def test_a_held_device_tells_too(device, link, handler, cloud, tmp_path):
    """How a held device is matters most."""
    device.start(*RECONCILING, "--state-dir", tmp_path, "--health")
    registration = handler.registration()
    handler.ack(registration["req"], "hold", "too many reconnections")
    device.wait_for_log("app.registration_held")
    assert "app" not in report(cloud, handler)   # telemetry is off: no work was due


def test_the_cloud_sets_the_interval(device, link, handler, cloud, tmp_path):
    """The domain `health` (HLT-5): one outside the limits is rejected, a
    good one is applied and kept over a restart."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path, "--health")
    bridge.registered(handler)
    assert bridge.take("state")["domains"]["health"]["n"] == 0

    bridge.desire({"interval_s": 299}, domain="health")
    assert bridge.take("state")["rejected"] == 1
    assert bridge.record.status["health"] == REJECTED
    bridge.replace({"interval_s": 600}, domain="health")   # the operator's answer
    assert bridge.take("state")["domains"]["health"]["n"] == 2   # the change's number
    assert device.stop().code == 0

    device.start(*RECONCILING, "--state-dir", tmp_path, "--health")
    bridge.registered(handler)
    assert report(cloud, handler)["interval_s"] == 600
