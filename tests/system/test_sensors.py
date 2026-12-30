"""The reference application's sensors, button and LED (app/ref_io.h;
api-design.md, section 34), simulated: each value is known in advance, as
it follows the number of readings and not the clock."""

from __future__ import annotations

import pytest
from conftest import COMMAND, EVENT, RECONCILING, REPLY, SERIAL, TELEMETRY
from recon_bridge import Bridge


def led(on, id="c-1") -> dict:
    return {"do": "led", "id": id, "on": on}


@pytest.mark.emqx
def test_each_reading_and_a_press_reach_the_cloud(device, link, broker, cloud):
    """Up by 0.250 degrees a reading; every fourth fails, and is null. The
    button is pressed at every tenth."""
    device.start("--io", "sim", "--io-fail-every", 4, "--publish-every", 150)
    for seq in range(12):
        temp = None if seq % 4 == 3 else 20000 + 250 * seq
        assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": seq, "temp_mc": temp, "supply_mv": 3300}
    press = cloud.wait_for_publish(EVENT)
    assert press.json() == {"button": "pressed", "n": 1}
    assert device.stop().code == 0


def test_a_button_pressed_often_is_told_at_most_once_a_second(device, link, broker, cloud):
    """A press each 200 ms: the events skip, and their counts say so."""
    device.start("--io", "sim", "--publish-every", 20, "--qos", 0)
    presses = [cloud.wait_for_publish(EVENT) for _ in range(4)]
    times = [p.record.mono_time for p in presses]
    assert all(b - a > 0.9 for a, b in zip(times, times[1:])), times
    counts = [p.json()["n"] for p in presses]
    assert counts[0] == 1
    assert all(b - a >= 2 for a, b in zip(counts, counts[1:])), counts


@pytest.mark.emqx
def test_the_led_is_answered_once_it_is_set(device, link, broker, cloud):
    device.start("--io", "sim")
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    for on in (True, False):
        cloud.publish(COMMAND, led(on, id=8), qos=1)
        device.wait_for_log("app.led", on=on)
        assert cloud.wait_for_publish(REPLY).json() == led(on, id=8)
    cloud.publish(COMMAND, led(1), qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"error": "malformed"}
    assert len(device.log_events("app.led")) == 2


def test_the_led_is_off_before_the_program_stops(device, link, broker, cloud):
    """Whoever stops it, such as systemd before a restart of the system: soon
    nothing is in control."""
    device.start("--io", "sim")
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    cloud.publish(COMMAND, led(True), qos=1)
    device.wait_for_log("app.led", on=True)
    assert device.stop().code == 0
    assert [e.get("on") for e in device.log_events("app.led")] == [True, False]


def test_a_device_without_an_led_says_so(device, link, broker, cloud):
    device.start()
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    cloud.publish(COMMAND, led(True), qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "led", "id": "c-1", "error": "unknown"}


@pytest.mark.emqx
@pytest.mark.parametrize("word", ["hold", "refused"])
def test_a_device_taken_out_of_service_switches_its_led_off(word, device, link, handler, cloud, tmp_path):
    """An LED command does nothing until the registration is stored. Held or
    refused, the device takes its safe state by itself, and no command
    changes that (cloud-guide.md, section 7)."""
    device.start(*RECONCILING, "--state-dir", tmp_path, "--io", "sim")
    registration = handler.registration()
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    cloud.publish(COMMAND, led(True), qos=1)
    device.wait_for_log("mqtt.gated")
    assert not device.log_events("app.led")

    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    cloud.publish(COMMAND, led(True), qos=1)
    device.wait_for_log("app.led", on=True)

    handler.ack(registration["req"], word, "taken out of service")
    device.wait_for_log("app.led", on=False)
    cloud.publish(COMMAND, led(True), qos=1)
    device.wait_for_log("mqtt.gated")
    device.expect_no_log("app.led", duration=0.5)


def test_the_button_is_a_capability(device, link, handler, cloud, tmp_path):
    """No press is told until the cloud enables telemetry (CFG-10)."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path, "--io", "sim")
    bridge.registered(handler)
    bridge.take("state")
    cloud.expect_no_publish(EVENT, duration=1)
    bridge.desire({"enabled": True, "interval_s": 1})
    assert cloud.wait_for_publish(EVENT, timeout=20).json() == {"button": "pressed", "n": 1}


def test_a_press_while_held_is_told_once_it_may_be(device, link, handler, cloud, tmp_path):
    """A held device sends no event (REG-8), and loses no press: it is told
    when the hold ends."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path, "--io", "sim")
    registration = bridge.registration(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    cloud.wait_for_publish(TELEMETRY)
    handler.ack(registration["req"], "hold", "taken out of service")
    device.wait_for_log("app.registration_held")
    cloud.expect_no_publish(EVENT, duration=11)   # the tenth reading, a second each

    handler.ack(registration["req"])
    assert cloud.wait_for_publish(EVENT).json() == {"button": "pressed", "n": 1}


@pytest.mark.parametrize("options", [("--io", "real"), ("--io-fail-every", 3)])
def test_what_it_has_not_is_a_configuration_error(options, device, link):
    device.start(*options)
    device.wait_for_log("app.config_error")
    device.wait_for_exit(code=2)
