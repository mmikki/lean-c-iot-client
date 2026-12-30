"""The system monitor on the device (app/ref_monitor.h; api-design.md,
section 39): days without an answer from the cloud take seconds here. The
broker answers all the time."""

from __future__ import annotations

import time

import pytest
from system_conftest import COMMAND, SERIAL, logged
from test_restart import registered, why

pytestmark = pytest.mark.needs("host-flash")

CHECK, CHECK_ACK = f"d2c/{SERIAL}/check", f"c2d/{SERIAL}/check/ack"
CHECK_S, RESTART_S, LONGEST_S = 3, 10, 25


def begin(device, tmp_path, **settings) -> None:
    """With a watchdog of 3 s its loop looks each second."""
    device.start(register=1, reg_ack_timeout=60000, flash_file=str(tmp_path / "flash.bin"), io=1, watchdog=3000,
                 **{"monitor_check": CHECK_S, "monitor_restart": RESTART_S, "monitor_longest": LONGEST_S, **settings})


def test_silence_restarts_the_board_ever_more_seldom_until_an_answer(
        device, link, handler, cloud, journal, tmp_path):
    device.expected_restarts = 2
    mark = journal.last_seq
    begin(device, tmp_path)
    assert "monitor" not in registered(device, handler, mark, journal)["app"]
    for _ in range(3):
        cloud.publish(CHECK_ACK, cloud.wait_for_publish(CHECK, 10).json(), qos=1)
    cloud.publish(COMMAND, {"do": "led", "id": "on", "on": True}, qos=1)
    device.wait_for_log("app.led", on=True)

    mark = journal.last_seq
    logged(journal, "app.check_reconnect", mark, timeout=4 * CHECK_S)
    logged(journal, "app.led", mark, timeout=2 * RESTART_S, on=False)  # its safe state
    first = logged(journal, "app.monitor_restarting", mark - 1, timeout=2).attributes
    assert first["restarts"] == 1 and first["kept"] and RESTART_S <= first["silent_s"] <= RESTART_S + 4
    logged(journal, "app.started", mark, timeout=15)
    mark = journal.last_seq
    while "monitor" not in (registration := handler.registration(timeout=20))["app"]:
        pass
    assert registration["app"]["monitor"] == {"restarts": 1, "silent_s": first["silent_s"]}
    assert why(registration) == "reset"

    second = logged(journal, "app.monitor_restarting", mark, timeout=3 * RESTART_S).attributes
    assert second["restarts"] == 2 and 2 * RESTART_S <= second["silent_s"] <= 2 * RESTART_S + 4
    logged(journal, "app.started", mark, timeout=15)
    while (registration := handler.registration(timeout=20))["app"]["monitor"]["restarts"] != 2:
        pass
    handler.ack(registration["req"])
    logged(journal, "app.registered", mark, timeout=10)
    assert device.stop(timeout=10).code == 0
    mark = journal.last_seq
    begin(device, tmp_path)
    assert "monitor" not in handler.registration(timeout=20)["app"]
    assert device.stop(timeout=10).code == 0


def test_a_held_device_never_restarts_for_that(device, link, handler, cloud, journal, tmp_path):
    begin(device, tmp_path)
    end = time.monotonic() + 2 * RESTART_S + 2
    while time.monotonic() < end:
        try:
            handler.ack(handler.registration(timeout=2)["req"], "hold", "withdrawn")
        except AssertionError:
            pass
    assert not device.log_events("app.monitor_restarting") and len(device.log_events("app.started")) == 1
    assert len(device.log_events("app.registration_held")) > 2
    assert device.stop(timeout=10).code == 0


def test_a_count_that_can_not_be_kept_waits_the_longest(device, link, handler, cloud, journal, tmp_path):
    device.expected_restarts = 1
    begin(device, tmp_path)
    handler.registration(timeout=20)
    assert device.stop(timeout=10).code == 0
    mark = journal.last_seq
    begin(device, tmp_path, flash_fail=1)
    logged(journal, "app.monitor_not_kept", mark, timeout=2 * RESTART_S)
    restarting = logged(journal, "app.monitor_restarting", mark, timeout=LONGEST_S)
    restart = restarting.attributes
    assert not restart["kept"] and restart["silent_s"] >= LONGEST_S
    logged(journal, "app.started", restarting.seq, timeout=15)
    device.power_off()


def test_off_it_asks_nothing(device, link, handler, cloud, journal, tmp_path):
    mark = journal.last_seq
    begin(device, tmp_path, monitor_check=0)
    registered(device, handler, mark, journal)
    device.expect_no_log("app.check", duration=3 * CHECK_S)
    assert not device.log_events("app.check_reconnect") and len(device.log_events("app.started")) == 1
    assert device.stop(timeout=10).code == 0
