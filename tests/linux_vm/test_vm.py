"""iotc-ref on a whole Linux system (api-design.md, section 36): what only
systemd, the kernel, the disk and the hardware watchdog can show."""

from __future__ import annotations

import random
import time

import pytest
from conftest import SLOW
from recon_bridge import Bridge
from system_conftest import MAINT, SERIAL, logged

import dcbor   # recon_bridge puts the PoC, and so these, on sys.path
from cloud import OK
from recon import h


def registered(device, handler, journal, mark: int, result: str = "stored") -> dict:
    """The next registration, answered, with its subscriptions in place."""
    registration = handler.registration(timeout=60 * SLOW)
    logged(journal, "app.subscribed", mark, timeout=10 * SLOW, filter=MAINT, ok=True)
    handler.ack(registration["req"], result, None if result == "stored" else "withdrawn")
    logged(journal, "app.registered" if result == "stored" else "app.registration_held", mark, timeout=10 * SLOW)
    return registration


def test_starts_registers_and_stops(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    registration = registered(device, handler, journal, mark)
    assert registration["serial"] == SERIAL and registration["app"] == {"version": "1.0.0"}
    assert device.sh("systemctl is-active iotc-ref").strip() == "active"
    device.stop()
    logged(journal, "app.stopped", mark)


def reason(registration: dict) -> str | None:
    return registration.get("platform", {}).get("boot", {}).get("reason")


def order(id: str) -> dict:
    return {"op": "restart", "id": id}


def shorten_the_services_watchdog(device, seconds: int) -> None:
    """For this start of the system only: the shipped unit's limit is a minute."""
    device.sh("mkdir -p /run/systemd/system/iotc-ref.service.d && "
              f"printf '[Service]\\nWatchdogSec={seconds}\\n' > /run/systemd/system/iotc-ref.service.d/test.conf && "
              "systemctl daemon-reload")  # fmt: skip


@pytest.mark.parametrize("held", [False, True], ids=["in service", "held"])
def test_an_order_reboots_the_system_once_and_the_registration_says_so(held, device, link, handler, cloud, journal):
    result = "hold" if held else "stored"
    mark = journal.last_seq
    device.start()
    assert reason(registered(device, handler, journal, mark, result)) is None
    boot = device.boot_id()

    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    registration = registered(device, handler, journal, mark, result)
    assert registration["app"] == {"version": "1.0.0", "last_order": "r-17"} and reason(registration) == "reset"
    after = device.boot_id()
    assert after != boot

    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    logged(journal, "app.maintenance", mark, order="done")
    assert journal.wait(lambda r: r.attributes.get("event") == "app.restarting", after=mark, timeout=1) is None
    assert device.boot_id() == after


def test_a_hung_program_is_started_again_without_a_reboot(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    boot = device.boot_id()
    assert device.sh("systemctl show -P WatchdogUSec iotc-ref").strip() == "1min"  # as shipped
    shorten_the_services_watchdog(device, 4)
    mark = journal.last_seq
    device.sh("systemctl restart iotc-ref")
    registered(device, handler, journal, mark)

    mark = journal.last_seq
    device.sh("kill -STOP $(systemctl show -P MainPID iotc-ref)")
    registration = registered(device, handler, journal, mark)
    assert device.sh("systemctl show -P NRestarts iotc-ref").strip() == "1"
    assert "Watchdog timeout" in device.sh("journalctl -u iotc-ref | cat")
    assert reason(registration) is None and device.boot_id() == boot


def test_a_program_that_keeps_crashing_is_never_given_up(device, link, handler, cloud, journal):
    """More often than systemd's own limit, five starts in ten seconds,
    would allow at this pace."""
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    device.sh("mkdir -p /run/systemd/system/iotc-ref.service.d && "
              "printf '[Service]\\nRestartSec=100ms\\n' > /run/systemd/system/iotc-ref.service.d/test.conf && "
              "systemctl daemon-reload")  # fmt: skip
    for n in range(1, 9):
        device.sh("p=$(systemctl show -P MainPID iotc-ref); kill -SEGV $p; "
                  f"until [ $(systemctl show -P NRestarts iotc-ref) = {n} ] && systemctl -q is-active iotc-ref; "
                  "do sleep 0.05; done", timeout=20)  # fmt: skip
        mark = journal.last_seq
    # Each start registered: the last one's is the one to answer.
    while True:
        try:
            registration = handler.registration(timeout=3 * SLOW)
        except AssertionError:
            break
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")


def test_a_crashed_kernel_is_reset_by_the_hardware_watchdog(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    boot = device.boot_id()
    mark = journal.last_seq
    device.sh_last("echo c > /proc/sysrq-trigger")
    registration = registered(device, handler, journal, mark)
    assert device.boot_id() != boot
    assert reason(registration) is None  # the program can't tell, and doesn't guess
    assert "Kernel panic" in device.console()


def test_a_service_that_will_not_stop_does_not_prevent_the_reboot(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    device.sh("systemd-run -q --unit=stubborn sh -c 'trap \"\" TERM; while :; do sleep 1; done'")
    boot = device.boot_id()
    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    assert registered(device, handler, journal, mark)["app"]["last_order"] == "r-17"
    assert device.boot_id() != boot


def test_a_reboot_that_hangs_is_ended_by_the_hardware_watchdog(device, link, handler, cloud, journal):
    """Even systemd's last step hangs: a program it runs just before the
    reboot."""
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    device.sh("mkdir -p /usr/lib/systemd/system-shutdown && "
              "printf '#!/bin/sh\\necho hangs > /dev/ttyS0\\nkill -STOP 1\\nsleep 1000\\n' > /usr/lib/systemd/system-shutdown/hang && "
              "chmod +x /usr/lib/systemd/system-shutdown/hang")  # fmt: skip
    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    assert registered(device, handler, journal, mark)["app"]["last_order"] == "r-17"
    assert "hangs" in device.console()
    device.sh("rm /usr/lib/systemd/system-shutdown/hang")


def test_a_full_disk_does_not_prevent_the_restart(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    boot = device.boot_id()
    device.sh("setpriv --reuid=iotc --regid=iotc --clear-groups "
              "sh -c 'cat /dev/zero > /var/lib/iotc-ref/full' || true; sync", timeout=60)  # fmt: skip
    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    logged(journal, "app.restarting", mark, order="r-17", kept=False)
    registration = registered(device, handler, journal, mark)
    assert device.boot_id() != boot
    assert registration["app"] == {"version": "1.0.0"}  # it can't say which order it was


def test_a_network_that_comes_late_is_waited_for(device, link, handler, cloud, journal):
    """By the client, which systemd starts at once, not after its own wait
    of up to two minutes for a network."""
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    device.sh("mv /etc/systemd/network/wired.network /root/; sync")  # synced: the power goes next
    boot, mark = device.boot_id(), journal.last_seq
    device.power_off()
    device.start()
    logged(journal, "app.started", mark, timeout=20 * SLOW)
    logged(journal, "conn.failed", mark, timeout=30 * SLOW)
    time.sleep(8)  # past the unit's RestartSec: it isn't restarted for that
    assert len([r for r in journal.records(mark) if r.attributes.get("event") == "app.started"]) == 1
    assert device.sh("systemctl show -P NRestarts iotc-ref").strip() == "0" and device.boot_id() != boot
    mark = journal.last_seq
    device.sh("mv /root/wired.network /etc/systemd/network/ && systemctl restart systemd-networkd")
    registered(device, handler, journal, mark)


def test_power_cuts_around_an_order(device, link, handler, cloud, journal):
    """Cut between 0 and 45 ms after the program took the order: the next
    start has it as done, or not at all."""
    last, ordered = None, None
    for cut in range(9):
        mark = journal.last_seq
        device.start()
        done = registered(device, handler, journal, mark)["app"].get("last_order")
        assert done in (last, ordered), (cut, done)
        last, ordered, mark = done, f"cut-{cut}", journal.last_seq
        if cut == 8:
            break
        cloud.publish(MAINT, order(ordered), qos=1)
        logged(journal, "app.maintenance", mark, order="restart")
        time.sleep(0.0065 * cut)
        device.power_off()


def test_power_cuts_while_the_configuration_changes(device, link, handler, cloud, journal):
    """The device starts with the content before the change or after it,
    whole, and the cloud and the device agree in the end."""
    bridge = Bridge(cloud, SERIAL)
    rng = random.Random(36)
    before, wanted, want = 0, 0, {}
    for cut in range(6):
        mark = journal.last_seq
        device.start()
        applied = logged(journal, "app.recon_applied", mark, timeout=60 * SLOW, domain="telemetry").attributes["every_ms"]
        assert applied in (before, wanted), (cut, applied)
        logged(journal, "recon.started", mark, damaged=0)
        bridge.registration(handler, timeout=60 * SLOW)
        logged(journal, "recon.state", mark, timeout=10 * SLOW, recon_state="online")
        bridge.take("state")
        want = {"enabled": True, "interval_s": 10 + cut}
        before, wanted = applied, 1000 * (10 + cut)
        bridge.desire(want)
        time.sleep(rng.uniform(0, 0.03))
        device.power_off()
    mark = journal.last_seq
    device.start()
    bridge.registration(handler, timeout=60 * SLOW)
    for _ in range(6):
        report = bridge.take("state", timeout=10 * SLOW)
        if not bridge.record.pending and bridge.record.status["telemetry"] == OK:
            break
    assert report["domains"]["telemetry"]["content"] == h(dcbor.encode(want))


def test_the_unit_confines_the_program(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    status = device.sh("cat /proc/$(systemctl show -P MainPID iotc-ref)/status")
    fields = dict(line.split(":\t", 1) for line in status.splitlines() if ":\t" in line)
    assert set(fields["Uid"].split()) == {"900"} and set(fields["Gid"].split()) == {"900"}
    assert int(fields["CapEff"], 16) == 0 and fields["NoNewPrivs"].strip() == "1"
    inside = "nsenter -t $(systemctl show -P MainPID iotc-ref) -m "
    for path, writable in (("/var/lib/iotc-ref", True), ("/etc", False), ("/usr/bin", False), ("/var", False),
                           ("/etc/iotc-ref", False)):  # fmt: skip
        # As root, so that only the unit's read-only system can refuse it.
        said = device.sh(f"{inside} touch {path}/x && echo wrote || echo refused")
        assert said.strip().endswith("wrote" if writable else "refused"), (path, said)
    assert device.sh(f"{inside} setpriv --reuid=iotc --regid=iotc --clear-groups systemctl reboot 2>&1; echo $?"
                     ).strip().splitlines()[-1] != "0"  # fmt: skip
