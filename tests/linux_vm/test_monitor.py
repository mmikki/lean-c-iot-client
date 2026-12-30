"""The system monitor on the emulated Linux device (api-design.md, section
39; maintenance-guide.md, section 5): the shipped units and programs, with
days that take seconds. Only the cloud's application falls silent here: the
broker, the network and every watchdog are fine."""

from __future__ import annotations

import re
import time
from pathlib import Path

import pytest
from conftest import ROOT, SLOW
from system_conftest import COMMAND, SERIAL, logged
from test_update import handler_has_one
from test_vm import reason, registered

CHECK, CHECK_ACK = f"d2c/{SERIAL}/check", f"c2d/{SERIAL}/check/ack"
# iotc-ref connects again after twice CHECK_S.
CHECK_S, SERVICE_S, RESTART_S, LONGEST_S = 3 * SLOW, 12 * SLOW, 18 * SLOW, 45 * SLOW


@pytest.fixture
def more_options() -> str:
    return f"--monitor-check {CHECK_S} --monitor-record /update/monitor"


@pytest.fixture
def more_settings() -> dict[str, str]:
    conf = (ROOT / "app/linux/iotc-monitor.conf").read_text()
    for key, value in {"service_s": SERVICE_S, "restart_s": RESTART_S, "longest_s": LONGEST_S, "spread_s": 2}.items():
        conf, n = re.subn(rf"(?m)^{key}=\d+$", f"{key}={value}", conf)
        assert n == 1, key
    return {
        "monitor/monitor.conf": conf,
        "monitor/units/iotc-monitor.service.d/test.conf":
            "[Service]\nExecStart=\nExecStart=/usr/bin/iotc-monitor /etc/iotc-ref/monitor/monitor.conf\n",
        "monitor/units/iotc-monitor.timer.d/test.conf":
            "[Timer]\nOnBootSec=\nOnUnitInactiveSec=\nOnBootSec=1\nOnUnitInactiveSec=1\nAccuracySec=100ms\n",
    }  # fmt: skip


def start(device, handler, journal, result: str = "stored") -> dict:
    mark = journal.last_seq
    device.start()
    return registered(device, handler, journal, mark, result)


def answers(cloud, seconds: float) -> int:
    """Be the cloud's application for a while; how many checks it answered."""
    end, n = time.monotonic() + seconds, 0
    while (left := end - time.monotonic()) > 0:
        try:
            check = cloud.wait_for_publish(CHECK, left).json()
        except AssertionError:
            break
        cloud.publish(CHECK_ACK, check, qos=1)
        n += 1
    return n


def up_s(device) -> float:
    return float(device.sh("cut -d' ' -f1 /proc/uptime"))


def unheard(handler, since: float) -> tuple[dict, float]:
    """The first registration after a restart by the monitor, not answered,
    and how long after `since` it came."""
    while True:
        registration = handler.registration(timeout=LONGEST_S + 60 * SLOW)
        if "monitor" in registration["app"]:
            return registration, time.monotonic() - since


def test_silence_is_met_step_by_step_and_an_answer_ends_it(device, link, handler, cloud, journal):
    start(device, handler, journal)
    boot, pid = device.boot_id(), device.sh("systemctl show -P MainPID iotc-ref")
    assert answers(cloud, 3 * CHECK_S) >= 2
    device.sh("date -s 2036-01-01")  # the date means nothing to it
    mark = journal.last_seq
    cloud.publish(COMMAND, {"do": "led", "id": "on", "on": True}, qos=1)
    logged(journal, "app.led", mark, timeout=10 * SLOW, on=True)

    mark, silent = journal.last_seq, time.monotonic()
    logged(journal, "app.check_reconnect", mark, timeout=4 * CHECK_S)
    assert device.boot_id() == boot and device.sh("systemctl show -P MainPID iotc-ref") == pid
    logged(journal, "app.led", mark, timeout=2 * SERVICE_S, on=False)  # stopped by systemd: safe first
    logged(journal, "app.started", mark, timeout=10 * SLOW)
    assert device.boot_id() == boot
    assert device.sh("cat /run/iotc-monitor/services").strip().isdigit()

    first, after = unheard(handler, silent)
    assert RESTART_S - CHECK_S <= after <= RESTART_S + 20 * SLOW
    assert first["app"]["monitor"]["restarts"] == 1 and reason(first) == "reset"
    assert RESTART_S <= first["app"]["monitor"]["silent_s"] <= RESTART_S + 6 * SLOW
    second_boot = device.boot_id()
    assert second_boot != boot

    # Twice as long now. Its own restart of the services comes first again.
    while up_s(device) < 2 * RESTART_S - 3:
        assert device.boot_id() == second_boot
        time.sleep(1)
    mark = journal.last_seq
    logged(journal, "app.stopped", mark, timeout=15 * SLOW)
    while (again := handler.registration(timeout=60 * SLOW))["app"]["monitor"]["restarts"] == 1:
        pass
    assert again["app"]["monitor"]["restarts"] == 2
    assert again["app"]["monitor"]["silent_s"] >= 3 * RESTART_S

    handler.ack(again["req"])
    device.sh("until [ \"$(cat /update/monitor)\" = '0 0' ]; do sleep 0.1; done", timeout=20)
    while handler_has_one(handler):  # what it sent while nobody answered
        pass
    mark = journal.last_seq
    device.sh("systemctl restart iotc-ref")
    assert "monitor" not in registered(device, handler, journal, mark)["app"]


@pytest.mark.parametrize("word", ["hold", "refused"])
def test_a_device_taken_out_of_service_never_restarts_for_that(word, device, link, handler, cloud, journal):
    device.start()
    handler.ack(handler.registration(timeout=60 * SLOW)["req"], word, "withdrawn")
    boot, pid = device.boot_id(), device.sh("systemctl show -P MainPID iotc-ref")
    while up_s(device) < 2 * RESTART_S:
        try:
            handler.ack(handler.registration(timeout=2)["req"], word, "withdrawn")
        except AssertionError:
            pass
    assert device.boot_id() == boot and device.sh("systemctl show -P MainPID iotc-ref") == pid
    assert device.sh("cat /update/monitor 2>/dev/null || true") == ""


def test_a_program_that_never_starts_is_silence_too(device, link, handler, cloud, journal):
    """Its unit gone, which a restart of the system brings back here."""
    start(device, handler, journal)
    boot = device.boot_id()
    device.sh("systemctl mask --runtime --now iotc-ref")
    registration, _ = unheard(handler, time.monotonic())
    assert registration["app"]["monitor"]["restarts"] == 1 and device.boot_id() != boot


def test_a_broken_network_is_repaired_without_a_restart_of_the_system(device, link, handler, cloud, journal):
    start(device, handler, journal)
    boot, mark = device.boot_id(), journal.last_seq
    device.sh("networkctl down $(ls /sys/class/net | grep '^en')")
    logged(journal, "app.started", mark, timeout=SERVICE_S + 20 * SLOW)
    registered(device, handler, journal, mark, timeout=RESTART_S - SERVICE_S)
    assert device.boot_id() == boot


def test_a_count_that_can_not_be_kept_and_an_update_make_it_wait(device, link, handler, cloud, journal):
    """The longest time: a broken disk is no loop of restarts."""
    start(device, handler, journal)
    boot = device.boot_id()
    device.sh("mount -o remount,ro /update")
    silent = time.monotonic()
    while time.monotonic() - silent < RESTART_S + 10:
        assert device.boot_id() == boot
        time.sleep(1)
    assert "can't store the count" in device.sh("journalctl -u iotc-monitor | cat")
    device.sh("mount -o remount,rw /update; echo 'installing u-1 1.1.0 - 0 x' > /update/last")
    # An update under way, or what looks like one: the same limit.
    while time.monotonic() - silent < LONGEST_S - CHECK_S - 5:
        assert device.boot_id() == boot
        time.sleep(1)
    registration, _ = unheard(handler, silent)
    assert registration["app"]["monitor"]["restarts"] == 1 and device.boot_id() != boot


class TestOff:
    """The timer on by mistake, but iotc-ref doesn't ask."""

    @pytest.fixture
    def more_options(self) -> str:
        return ""

    def test_without_checks_the_monitor_does_nothing(self, device, link, handler, cloud, journal):
        start(device, handler, journal)
        boot, pid = device.boot_id(), device.sh("systemctl show -P MainPID iotc-ref")
        assert device.sh("cat /run/iotc-ref/heard") == "off\n"
        while up_s(device) < RESTART_S + 10:
            time.sleep(1)
        assert device.boot_id() == boot and device.sh("systemctl show -P MainPID iotc-ref") == pid
        assert int(device.sh("journalctl -u iotc-monitor | grep -c Finished")) > 5


def test_as_shipped_it_is_off():
    """Only a test's own hook enables it (test-monitor.service)."""
    assert "iotc-monitor" not in "".join(
        line for line in (ROOT / "scripts/linux-vm.sh").read_text().splitlines() if "enable" in line)
    assert "--monitor-check" not in Path(ROOT / "app/linux/iotc-ref.service").read_text()
