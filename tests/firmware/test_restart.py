"""An ordered restart and the watchdog on the device (app/ref_maint.h,
boards/mps2-an386/board.h; api-design.md, section 35): the firmware resets
its board, in the same QEMU, and registers again."""

from __future__ import annotations

import shutil

import pytest
from system_conftest import COMMAND, MAINT, logged

pytestmark = pytest.mark.needs("host-flash")

CUT_EXIT = 75  # flash_file.h, FLASH_FILE_CUT_EXIT
HANG_CLIENT, HANG_TELEMETRY = 1, 2  # app/freertos/iotc_ref_fw.c


def order(id: str) -> dict:
    return {"op": "restart", "id": id}


def begin(device, tmp_path, **settings) -> None:
    """One registration a run: a resend would be left for the next one."""
    device.start(register=1, reg_ack_timeout=30000, flash_file=str(tmp_path / "flash.bin"), io=1, **settings)


def registered(device, handler, mark: int, journal, result: str = "stored") -> dict:
    """The next registration, answered, with its subscriptions in place."""
    registration = handler.registration(timeout=30)
    logged(journal, "app.subscribed", mark, timeout=10, filter=MAINT, ok=True)
    handler.ack(registration["req"], result, None if result == "stored" else "withdrawn")
    logged(journal, "app.registered" if result == "stored" else "app.registration_held", mark, timeout=10)
    return registration


def why(registration: dict) -> str:
    return registration["platform"]["boot"]["reason"]


@pytest.mark.parametrize("held", [False, True], ids=["in service", "held"])
def test_an_order_resets_the_board_once_and_the_registration_says_so(
        held, device, link, handler, cloud, journal, tmp_path):
    device.expected_restarts = 2
    mark = journal.last_seq
    begin(device, tmp_path)
    first = registered(device, handler, mark, journal, "hold" if held else "stored")
    assert first["app"] == {"version": "1.0.0"} and why(first) == "power_on"
    if not held:
        cloud.publish(COMMAND, {"do": "led", "id": "on", "on": True}, qos=1)
        device.wait_for_log("app.led", on=True)

    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    logged(journal, "app.led", mark, on=False)  # its safe state
    logged(journal, "app.restarting", mark, order="r-17", kept=True)
    second = registered(device, handler, mark, journal, "hold" if held else "stored")
    assert second["app"] == {"version": "1.0.0", "last_order": "r-17"} and why(second) == "reset"
    assert device.running  # the same QEMU

    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    logged(journal, "app.maintenance", mark, order="done")
    cloud.publish(MAINT, order("r-18"), qos=1)
    third = registered(device, handler, mark, journal)
    assert third["app"]["last_order"] == "r-18" and why(third) == "reset"
    assert device.stop(timeout=10).code == 0


def test_orders_with_new_ids_do_not_keep_the_board_restarting(device, link, handler, cloud, journal, tmp_path):
    """Three at once, then one an hour. What was used is in the flash, so a
    restart doesn't clear it (CMD-3)."""
    device.expected_restarts = 3
    mark = journal.last_seq
    begin(device, tmp_path)
    registered(device, handler, mark, journal)
    for n in range(3):
        mark = journal.last_seq
        cloud.publish(MAINT, order(f"r-{n}"), qos=1)
        device.wait_for_log("app.restarting", order=f"r-{n}", kept=True)
        assert registered(device, handler, mark, journal)["app"]["last_order"] == f"r-{n}"
    mark = journal.last_seq
    cloud.publish(MAINT, order("r-0"), qos=1)   # not only the last one is known
    logged(journal, "app.maintenance", mark, order="done")
    cloud.publish(MAINT, order("r-3"), qos=1)
    logged(journal, "app.orders_refused", mark, since_start=1)
    device.expect_no_log("app.restarting", duration=1)
    assert device.stop(timeout=10).code == 0


@pytest.mark.parametrize("task", [HANG_CLIENT, HANG_TELEMETRY], ids=["client", "telemetry"])
def test_a_task_that_hangs_ends_in_the_watchdogs_reset(task, device, link, handler, cloud, journal, tmp_path):
    """Either task: the client's loop feeds the watchdog, and only if the
    telemetry task runs. The network still has the old connection, which
    nobody closed."""
    device.expected_restarts = 1
    mark = journal.last_seq
    begin(device, tmp_path, watchdog=6000, hang=task)
    first = registered(device, handler, mark, journal)
    assert why(first) == "power_on"
    mark = journal.last_seq
    device.wait_for_line("board: watchdog", timeout=15)
    again = registered(device, handler, mark, journal)
    assert why(again) == "watchdog" and again["app"] == {"version": "1.0.0"}
    assert again["req"] != first["req"]
    assert device.stop(timeout=10).code == 0


def test_an_idle_device_feeds_its_watchdog(device, link, handler, cloud, journal, tmp_path):
    """Nothing happens for two of its limits, with a keep-alive of 300 s."""
    mark = journal.last_seq
    begin(device, tmp_path, watchdog=3000)
    registered(device, handler, mark, journal)
    device.wait_for_log("app.started")
    device.expect_no_log("app.started", duration=7)
    assert device.stop(timeout=10).code == 0


def test_a_power_cut_while_the_order_is_kept(device, link, handler, cloud, journal, tmp_path):
    """At each program and erase that keeping it takes: the next start has
    the order as done or not at all, and takes it again only if not."""
    flash, kept = tmp_path / "flash.bin", tmp_path / "kept.bin"

    def run(**settings) -> dict:
        mark = journal.last_seq
        begin(device, tmp_path, **settings)
        return registered(device, handler, mark, journal)

    def ordered() -> str:
        mark = journal.last_seq
        cloud.publish(MAINT, order("r-17"), qos=1)
        return logged(journal, "app.maintenance", mark).attributes["order"]

    run()  # a new flash, formatted
    assert device.stop(timeout=10).code == 0
    shutil.copyfile(flash, kept)
    run()
    assert device.stop(timeout=10).code == 0
    before = device.log_events("app.stopped")[-1]["flash_ops"]
    shutil.copyfile(kept, flash)
    run()
    device.expected_restarts += 1
    mark = journal.last_seq
    assert ordered() == "restart"
    after = logged(journal, "app.stopped", mark).attributes["flash_ops"]
    logged(journal, "app.started", mark)
    device.power_off()
    assert before < after <= before + 10

    found = {}
    for cut in range(before + 1, after + 1):
        shutil.copyfile(kept, flash)
        run(flash_cut=cut)
        assert ordered() == "restart"
        device.wait_for_exit(timeout=10, code=CUT_EXIT)
        found[cut] = run()["app"].get("last_order")
        mark = journal.last_seq
        again = ordered()
        assert (found[cut], again) in ((None, "restart"), ("r-17", "done")), cut
        if again == "restart":
            device.expected_restarts += 1
            logged(journal, "app.started", mark)
        device.power_off()
    assert found[before + 1] is None, found
    assert len(device.log_events("store.formatted")) == 1  # the first start's
    assert not device.log_events("store.failed")
