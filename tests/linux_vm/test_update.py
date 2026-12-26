"""A signed update on the emulated Linux device (api-design.md, section 38;
maintenance-guide.md, section 9). scripts/linux-vm.sh makes the bundles, and
what is wrong with each."""

from __future__ import annotations

import random
import time

import pytest
from conftest import SLOW
from system_conftest import MAINT, logged
from test_vm import SYSTEM_A, grubenv, registered, registered_again, system_hash

BUNDLE = 147_000_000  # about what a whole system's has
INSTALLED_S = 180     # at most, from the order to the next system's registration: install_s and a start


def update(version: str, id: str = "u-42") -> dict:
    return {"op": "update", "id": id, "version": version}


def report(version: str, result: str, id: str = "u-42", **more) -> dict:
    return {"id": id, "version": version, "result": result, **more}


def runs(device) -> str:
    """The system that runs: A or B."""
    return device.sh("sed 's/.*rauc.slot=\\([AB]\\).*/\\1/' /proc/cmdline").strip()


def start(device, handler, journal, result: str = "stored") -> dict:
    mark = journal.last_seq
    device.start()
    return registered(device, handler, journal, mark, result)


def install(device, handler, cloud, journal, version: str, result: str = "stored", kept: bool = True) -> None:
    """Order an update, and see it through its trial. kept: iotc-ref's own storage takes the order."""
    mark = journal.last_seq
    cloud.publish(MAINT, update(version), qos=1)
    on_trial = registered(device, handler, journal, mark, result, timeout=INSTALLED_S)
    assert on_trial["app"]["update"] == report(version, "trial")
    assert on_trial["app"].get("last_order") == ("u-42" if kept else None)
    mark = journal.last_seq
    confirmed = registered_again(handler, journal, mark, result)
    assert confirmed["app"]["update"] == report(version, "installed")
    assert runs(device) == "B"


@pytest.mark.parametrize("held", [False, True], ids=["in service", "held"])
def test_an_update_runs_on_trial_and_stays(held, device, link, handler, cloud, journal, updates):
    result = "hold" if held else "stored"
    first = start(device, handler, journal, result)
    assert first["app"] == {"version": "1.0.0"}
    built = system_hash(device)
    install(device, handler, cloud, journal, "1.1.0", result)
    env = grubenv(device)
    assert env["ORDER"] == "B A" and env["B_OK"] == "1" and env["B_TRY"] == "0" and env["A_OK"] == "1"
    assert system_hash(device) == built  # the way back is as its maker built it
    assert device.sh("systemctl --failed --plain --no-legend | cat") == ""

    mark = journal.last_seq
    device.power_off()
    device.start()
    again = registered(device, handler, journal, mark, result)
    assert again["app"] == {"version": "1.1.0", "last_order": "u-42", "update": report("1.1.0", "installed")}
    assert runs(device) == "B"

    mark = journal.last_seq
    cloud.publish(MAINT, update("1.1.0"), qos=1)  # the same order: done once
    logged(journal, "app.maintenance", mark, order="done")


@pytest.mark.parametrize("version", ["1.4.0", "1.4.1", "1.4.2", "1.4.3", "0.9.0"],
                         ids=["another version", "another maker", "expired", "another model", "too old"])  # fmt: skip
def test_what_is_wrong_is_refused_and_nothing_is_switched(version, device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    boot, mark = device.boot_id(), journal.last_seq
    cloud.publish(MAINT, update(version), qos=1)
    registration = registered_again(handler, journal, mark)
    assert registration["app"]["update"] == report(version, "refused")
    assert device.boot_id() == boot
    env = grubenv(device)
    assert env["ORDER"] == "A B" and env["A_OK"] == "1" and env["A_TRY"] == "0" and env["B_OK"] == "0"


def test_a_server_that_fails_is_reported(device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    boot, mark = device.boot_id(), journal.last_seq
    cloud.publish(MAINT, update("7.7.7", "u-1"), qos=1)  # not there
    assert registered_again(handler, journal, mark)["app"]["update"] == report("7.7.7", "failed", "u-1")

    updates.server.socket.close()  # nobody listens
    mark = journal.last_seq
    cloud.publish(MAINT, update("1.1.0", "u-2"), qos=1)
    assert registered_again(handler, journal, mark)["app"]["update"] == report("1.1.0", "failed", "u-2")
    assert grubenv(device)["ORDER"] == "A B" and device.boot_id() == boot


def test_an_installation_that_is_stuck_is_given_up(device, link, handler, cloud, journal, updates):
    """After install_s, shorter here, which RAUC's own limits are longer than:
    the system restarts, as nothing else frees what is stuck in the kernel.
    The device stays in service until then, and a new order works after."""
    start(device, handler, journal)
    # Until the system restarts. The other tests' is long enough for a slow machine.
    device.sh(f"sed 's/^install_s=.*/install_s={20 * SLOW}/' /etc/iotc-update.conf > /run/short.conf && "
              "mount --bind /run/short.conf /etc/iotc-update.conf && systemctl restart iotc-update", timeout=30)
    updates.stall_after, mark, boot = 5_000_000, journal.last_seq, device.boot_id()
    cloud.publish(MAINT, update("1.1.0"), qos=1)
    updates.wait_for(5_000_000, 15 * SLOW)
    cloud.publish(MAINT, update("1.2.0", "u-43"), qos=1)
    logged(journal, "app.update_not_taken", mark, order="u-43")
    registration = registered(device, handler, journal, mark, timeout=150)
    assert registration["app"] == {"version": "1.0.0", "last_order": "u-42", "update": report("1.1.0", "failed")}
    assert device.boot_id() != boot and grubenv(device)["ORDER"] == "A B"
    updates.stall_after, mark = None, journal.last_seq
    cloud.publish(MAINT, update("1.1.0", "u-44"), qos=1)
    on_trial = registered(device, handler, journal, mark, timeout=INSTALLED_S)
    assert on_trial["app"]["update"] == report("1.1.0", "trial", "u-44")


def test_software_that_can_not_connect_gives_way_to_the_old(device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    built = system_hash(device)
    mark = journal.last_seq
    cloud.publish(MAINT, update("1.3.0"), qos=1)
    logged(journal, "app.restarting", mark, timeout=INSTALLED_S * SLOW, order="u-42")
    registration = handler.registration(timeout=150 * SLOW)
    handler.ack(registration["req"])
    assert registration["app"] == {"version": "1.0.0", "last_order": "u-42", "update": report("1.3.0", "went_back")}
    assert runs(device) == "A" and system_hash(device) == built
    device.sh("until grub-editenv /efi/grubenv list | grep -q '^A_TRY=0'; do sleep 0.05; done")
    env = grubenv(device)
    assert env["ORDER"].startswith("A") and env["B_OK"] == "0"


def test_a_cloud_that_is_silent_during_the_trial_sends_the_device_back(device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    mark = journal.last_seq
    cloud.publish(MAINT, update("1.1.0"), qos=1)
    on_trial = handler.registration(timeout=INSTALLED_S * SLOW)  # and no answer
    assert on_trial["app"]["update"] == report("1.1.0", "trial")
    assert runs(device) == "B"
    while True:
        registration = handler.registration(timeout=120 * SLOW)
        if registration["app"]["version"] == "1.0.0":
            break
    handler.ack(registration["req"])
    assert registration["app"]["update"] == report("1.1.0", "went_back")
    logged(journal, "app.registered", mark)
    mark = journal.last_seq
    cloud.publish(MAINT, update("1.1.0", "u-43"), qos=1)  # the same version, ordered again
    on_trial = registered(device, handler, journal, mark, timeout=INSTALLED_S)
    assert on_trial["app"]["update"] == report("1.1.0", "trial", "u-43")


def test_after_a_security_fix_the_old_version_never_starts_again(device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    install(device, handler, cloud, journal, "1.2.0")  # which allows none older than itself
    assert grubenv(device)["A_OK"] == "0"
    device.sh("grub-editenv /efi/grubenv set B_TRY=1; sync")  # interrupted starts
    mark = journal.last_seq
    device.power_off()
    device.start()
    registered(device, handler, journal, mark)
    assert runs(device) == "B"


def test_full_storage_does_not_stop_an_update(device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    device.sh("for size in 1M 1k; do dd if=/dev/zero bs=$size status=none >> /data/full; sync; done || true", timeout=60)
    install(device, handler, cloud, journal, "1.1.0", kept=False)


def test_a_changed_old_system_is_reported_and_updated(device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    # In the last block, which no file uses.
    device.sh(f"echo changed | dd of={SYSTEM_A} bs=1 seek=$((700 * 1048576 - 100)) conv=notrunc,fsync 2>/dev/null")
    mark = journal.last_seq
    cloud.publish(MAINT, update("1.1.0"), qos=1)
    on_trial = registered(device, handler, journal, mark, timeout=INSTALLED_S)
    assert on_trial["app"]["update"] == report("1.1.0", "trial", old_changed=True)


def test_a_device_that_lost_its_time_is_updated(device, link, handler, cloud, journal, updates):
    """Its clock says 1970: the system then takes its own date of building."""
    device.clock("1970-01-01T00:00:00")
    start(device, handler, journal)
    install(device, handler, cloud, journal, "1.1.0")


def test_a_clock_years_ahead_fails_the_download_and_says_so(device, link, handler, cloud, journal, updates):
    """The signature's check goes by the time of signing, but the server's
    certificate has expired for this clock (38.13)."""
    device.clock("2036-01-01T00:00:00")
    start(device, handler, journal)
    mark = journal.last_seq
    cloud.publish(MAINT, update("1.1.0"), qos=1)
    assert registered_again(handler, journal, mark)["app"]["update"] == report("1.1.0", "failed")


def test_power_cuts_while_it_installs(device, link, handler, cloud, journal, updates):
    """At any point of the download, the old system starts and says that it
    failed; the last time, it is left alone."""
    rng = random.Random(38)
    start(device, handler, journal)
    for cut in range(4):
        updates.sent, mark = 0, journal.last_seq
        cloud.publish(MAINT, update("1.1.0", f"u-{cut}"), qos=1)
        updates.wait_for(rng.randrange(1, BUNDLE), INSTALLED_S * SLOW)
        device.power_off()
        device.start()
        registration = registered(device, handler, journal, mark)
        assert registration["app"]["version"] == "1.0.0"
        assert registration["app"]["update"] == report("1.1.0", "failed", f"u-{cut}")
        assert runs(device) == "A"
    install(device, handler, cloud, journal, "1.1.0")


def test_power_cuts_around_the_switch_and_the_trial(device, link, handler, cloud, journal, updates):
    """One system or the other starts, whole, and the device can be updated
    in the end."""
    rng = random.Random(83)
    start(device, handler, journal)
    version = "1.0.0"
    for cut in range(5):
        mark = journal.last_seq
        cloud.publish(MAINT, update("1.1.0", f"u-{cut}"), qos=1)
        logged(journal, "app.updating", mark, timeout=10 * SLOW)
        updates.sent = 0
        updates.wait_for(120_000_000, INSTALLED_S * SLOW)
        time.sleep(rng.uniform(0.2, 6))  # the end of the writing, the switch, the restart, the new system's start
        device.power_off()
        while handler_has_one(handler):
            pass
        mark = journal.last_seq
        device.start()
        registration = registered(device, handler, journal, mark)
        version, last = registration["app"]["version"], registration["app"]["update"]
        assert version in ("1.0.0", "1.1.0")
        assert last["result"] in (("trial", "installed") if version == "1.1.0" else ("failed", "went_back")), registration
        if version == "1.1.0":
            break
    if version == "1.0.0":
        install(device, handler, cloud, journal, "1.1.0")


ENV = "/efi/grubenv"
DAMAGE = {
    "gone": f"rm {ENV}",
    "empty": f": > {ENV}",
    "zeros": f"head -c 1024 /dev/zero > {ENV}",
    "random": f"head -c 1024 /dev/urandom > {ENV}",
    "half": f"truncate -s 512 {ENV}",
    "no order": f"grub-editenv {ENV} unset ORDER",
    "none may start": f"grub-editenv {ENV} set A_OK=0 B_OK=0",
}


def test_a_damaged_boot_state_is_repaired(device, link, handler, cloud, journal, updates):
    """The device starts whatever is left of the boot loader's state, which is
    whole again after, and can be updated."""
    start(device, handler, journal)
    for what, damage in DAMAGE.items():
        device.sh(f"until grub-editenv {ENV} list | grep -q '^A_TRY=0'; do sleep 0.05; done; {damage}; sync")
        device.power_off()
        start(device, handler, journal)
        device.sh(f"until grub-editenv {ENV} list | grep -q '^A_TRY=0'; do sleep 0.05; done")
        env = grubenv(device)
        assert runs(device) == "A", what
        assert env["ORDER"] == "A B" and env["A_OK"] == "1" and env["B_OK"] == "0", (what, env)
        assert device.sh(f"stat -c %s {ENV}").strip() == "1024", what
    install(device, handler, cloud, journal, "1.1.0")


def console_says(device, text: str, times: int = 1) -> None:
    end = time.monotonic() + 40 * SLOW
    while device.console().count(text) < times:
        assert time.monotonic() < end, device.console()[-2000:]
        time.sleep(0.1)


def test_a_system_that_does_not_load_gives_way_but_never_to_a_retired_one(
        device, link, handler, cloud, journal, updates):
    """B is still empty here. The boot loader never ends at its prompt."""
    start(device, handler, journal)
    device.sh(f"grub-editenv {ENV} set ORDER='B A' B_OK=1 B_TRY=0 A_OK=1 A_TRY=0; sync")
    device.power_off()
    start(device, handler, journal)
    assert runs(device) == "A" and "starting system B" in device.console()

    device.sh(f"until grub-editenv {ENV} list | grep -q '^A_TRY=0'; do sleep 0.05; done; "
              f"grub-editenv {ENV} set A_OK=0; sync")  # retired after a security fix
    device.power_off()
    device.start()
    console_says(device, "no system loads: restarting", times=2)
    assert "starting system A" not in device.console() and "grub>" not in device.console()
    device.power_off()


def handler_has_one(handler) -> bool:
    try:
        handler.registration(timeout=0.2)
    except AssertionError:
        return False
    return True


def test_iotc_update_takes_no_nonsense_from_iotc_refs_user(device, link, handler, cloud, journal, updates):
    start(device, handler, journal)
    ask = ("use Socket; socket(S, AF_UNIX, SOCK_SEQPACKET, 0); connect(S, sockaddr_un(\"/run/iotc-update.sock\")) or die; "
           "send(S, $ARGV[0], 0); recv(S, $r, 200, 0); print $r")  # fmt: skip
    for text in ("install u-1 ../../x", "install u-1 -f", "install u-1 1.1.0;reboot", "reboot", "works now"):
        said = device.sh(f"setpriv --reuid=iotc --regid=iotc --clear-groups perl -e '{ask}' '{text}'")
        assert said.strip() == "bad", text
    assert updates.asked == []
