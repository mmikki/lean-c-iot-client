"""The health report (docs/health-report.md; api-design.md, section 48):
iotc-ref --health, against the broker with the test-broker's access rules.
The first report goes within a random minute after the device may tell, so
these tests wait up to that long. When reports go is the unit tests'
(tests/unit/test_health.c), on a clock of their own."""

from __future__ import annotations

import time

import pytest
from cloud import REJECTED
from conftest import COMMAND, MAINT, RECONCILING, SERIAL, TELEMETRY, ping
from modem import Modem
from recon_bridge import Bridge, flood

HEALTH = f"d2c/{SERIAL}/health"
FIRST_S = 60 + 10


def report(cloud, handler) -> dict:
    message = cloud.wait_for_publish(HEALTH, FIRST_S)
    assert message.qos == 1
    return handler.check("health.schema.json", message.json())


def telemetry_on(device, handler, cloud, tmp_path) -> None:
    """A device that keeps its telemetry on, each second, and is stopped."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    cloud.wait_for_publish(TELEMETRY)
    assert device.stop().code == 0


def start_again(device, tmp_path, *options) -> None:
    """Its telemetry is due from the start now."""
    device.start("--register", "--reg-ack-timeout", 20000, "--state-dir", tmp_path, "--health", *options)


def with_work(device, handler, cloud, tmp_path, *options) -> dict:
    """The first report of a registered device. It may go right after the
    registration's answer, before much work was due: then from the start."""
    for _ in range(4):
        start_again(device, tmp_path, *options)
        registration = handler.registration()
        cloud.expect_no_publish(HEALTH, duration=3.5)
        handler.ack(registration["req"])
        device.wait_for_log("app.registered")
        told = report(cloud, handler)
        if told.get("app", {"expected": 0})["expected"] >= 4:
            break
        assert device.stop().code == 0
    return told


@pytest.mark.emqx
def test_a_registered_device_tells_how_it_is(device, link, handler, cloud, tmp_path):
    """Nothing before the registration is stored. Then the client's own
    counts, the telemetry as its work, and the sensor that failed."""
    telemetry_on(device, handler, cloud, tmp_path)
    told = with_work(device, handler, cloud, tmp_path, "--io", "sim", "--io-fail-every", 2)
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


@pytest.mark.emqx
def test_a_held_device_has_no_work_to_do(device, link, handler, cloud, tmp_path):
    """Its telemetry is on, and the client refuses the readings. They aren't
    done, and nobody expects them: a cloud would take a device that somebody
    held for one that doesn't work. Its sensor's trouble is told all the same."""
    telemetry_on(device, handler, cloud, tmp_path)
    start_again(device, tmp_path, "--io", "sim", "--io-fail-every", 2)
    registration = handler.registration()
    device.wait_for_log("app.not_published", topic=TELEMETRY, why="IOTC_E_GATED")
    time.sleep(2.5)
    handler.ack(registration["req"], "hold", "a person looks at it")
    told = report(cloud, handler)
    assert "app" not in told, told["app"]
    assert [p["code"] for p in told["problems"]] == ["sensor_read"]


def test_a_reading_that_the_client_refuses_isnt_done(device, link, handler, cloud, tmp_path):
    """Here for its publish limit, a byte a second, which few readings fit in."""
    telemetry_on(device, handler, cloud, tmp_path)
    told = with_work(device, handler, cloud, tmp_path, "--publish-limit", "1,1")
    refused = [e for e in device.log_events("app.not_published") if e.get("why") == "IOTC_E_RATE"]
    assert 0 < told["app"]["expected"] - told["app"]["done"] <= len(refused), told["app"]
    assert "publish_limit" in [p["code"] for p in told["problems"]]


def test_what_was_refused_for_its_limit_is_a_problem(device, link, handler, cloud, tmp_path):
    """Too many orders to restart, too many commands (CMD-3) and too many
    changes of a domain (CMD-4): each is a fault or an attack. A count says
    how many were refused; of changes only that they wait."""
    for n in range(4):
        device.start("--register", "--reg-ack-timeout", 60000, "--state-dir", tmp_path, "--health")
        handler.ack(handler.registration()["req"])
        device.wait_for_log("app.registered")
        cloud.publish(MAINT, {"op": "restart", "id": f"r-{n}"}, qos=1)
        if n < 3:
            device.wait_for_exit(code=3)
    device.wait_for_log("app.orders_refused", since_start=1)
    for n in range(50):
        cloud.publish(COMMAND, ping(n), qos=1)
    device.wait_for_log("app.commands_refused")
    flood(cloud, SERIAL, 40)
    device.wait_for_log("recon.ignored", recon_why="too_often")
    deadline = time.monotonic() + FIRST_S + 10
    while time.monotonic() < deadline:   # the first report may have gone before the commands came
        problems = {p["code"]: p.get("count", 1) for p in report(cloud, handler).get("problems", [])}
        if "commands_refused" in problems and "config_waits" in problems:
            break
    assert problems["orders_refused"] == 1 and 40 <= problems["commands_refused"] <= 48, problems
    assert problems["config_waits"] == 1, problems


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


@pytest.fixture
def modem(tmp_path):
    with Modem(tmp_path / "modem") as m:
        yield m


def test_a_modems_trouble_is_in_the_report(device, link, handler, cloud, modem, tmp_path):
    """HLT-6: iotc-ref's example driver hears of each loss as it happens, and
    the report has them: also a modem that starts anew, once with its port
    staying and once with it going, as on USB."""
    device.start("--register", "--reg-ack-timeout", 120000, "--state-dir", tmp_path, "--health",
                 "--modem", modem.path)  # fmt: skip
    registration = handler.registration()   # nothing is told before its answer: time for the trouble
    modem.settle()
    modem.register()
    modem.open_data()
    modem.settle()

    modem.lose(no_network=True)
    modem.settle()
    modem.register(cell=0x0200)
    modem.open_data()
    modem.settle()
    modem.lose(refused=15)
    modem.settle()
    modem.register(cell=0x0200)
    modem.open_data()
    modem.settle()
    modem.end_data()
    time.sleep(1.2)
    modem.open_data()
    modem.restart()
    modem.register(cell=0x0200)
    modem.open_data()
    modem.settle()
    modem.vanish()
    time.sleep(1.2)
    modem.appear()
    modem.register(cell=0x0200)
    modem.open_data()
    modem.settle()

    handler.ack(registration["req"])
    told = report(cloud, handler)
    cellular = told["cellular"]
    assert told["link"]["type"] == "cellular" and told["link"]["downs"] == 5
    assert told["link"]["segments"] > 0
    assert (cellular["registrations_lost"], cellular["pdp_drops"], cellular["modem_resets"]) == (2, 3, 2)
    assert cellular["rejects"] == {"15": 1}
    assert cellular["cell_changes"] == 1
    assert cellular["last_loss"]["layer"] == "modem"
    assert (cellular["tech"], cellular["operator"], cellular["pdp_address"]) == ("lte_m", "24405", "private")
    assert (cellular["rsrp_dbm"], cellular["sinr_db"], cellular["band"]) == (-81, 19, 20)
    assert device.stop().code == 0


def test_a_slow_modem_holds_nothing_up(device, link, handler, cloud, modem, tmp_path):
    """One that isn't there at first, and then answers in 3 s: neither the
    client nor its end waits for it."""
    modem.vanish()
    modem.answers_in_s = 3
    device.start("--publish-every", 500, "--health", "--modem", modem.path)
    device.wait_connected()
    modem.appear()
    modem.register()
    message = report(cloud, handler)
    assert message["client"]["published"] > 0
    begun = time.monotonic()
    assert device.stop().code == 0
    assert time.monotonic() - begun < 2.5
    assert device.wait_for_log("app.stopped")["longest_step_us"] < 1_500_000
