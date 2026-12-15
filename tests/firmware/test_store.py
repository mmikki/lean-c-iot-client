"""Step 14 (api-design.md, section 24): the FreeRTOS PAL's store, LittleFS
on the board's flash. QEMU's board has none, so a host file stands for it
(boards/mps2-an386/flash_file.c), at the STM32C5's geometry: what the
device stores outlives QEMU, and a test can cut the power at any program
or erase of it (CFG-6, RCN-14)."""

from __future__ import annotations

import shutil

import pytest
from system_conftest import TELEMETRY

CUT_EXIT = 75  # flash_file.h, FLASH_FILE_CUT_EXIT
# One registration a run: a resend, the ack being late, would be left for
# the next run's handler.register(), which would answer the stale one.
REGISTERING = {"register": 1, "reg_ack_timeout": 30000}


def configure_telemetry(handler, version: str, interval_s: int) -> dict:
    handler.configure("telemetry", version, {"enabled": True, "interval_s": interval_s})
    return handler.config_ack("telemetry")


def test_a_new_flash_is_formatted_and_the_domains_applied_are_kept_across_a_restart(
        device, link, handler, cloud, tmp_path):
    """The cloud sends nothing after the restart: the device registers the
    version it kept, and applies it at the start."""
    flash = tmp_path / "flash.bin"
    device.start(**REGISTERING, flash_file=str(flash))
    device.wait_for_log("store.formatted", bytes=256 * 1024)
    assert handler.register(timeout=20)["config"]["telemetry"] == "0"
    assert configure_telemetry(handler, "12", 1)["result"] == "applied"
    cloud.wait_for_publish(TELEMETRY)
    assert device.stop().code == 0
    assert flash.stat().st_size == 256 * 1024

    device.start(**REGISTERING, flash_file=str(flash))
    device.wait_for_log("app.config", domain="telemetry", version="12", every_ms=1000, restored=True)
    assert handler.register(timeout=20)["config"]["telemetry"] == "12"
    cloud.wait_for_publish(TELEMETRY)
    device.expect_no_log("store.formatted", duration=0)
    device.expect_no_log("store.failed", duration=0)


def test_without_a_flash_a_restart_turns_telemetry_off_again(device, link, handler, cloud):
    device.start(**REGISTERING)
    handler.register(timeout=20)
    assert configure_telemetry(handler, "12", 1)["result"] == "applied"
    assert device.stop().code == 0

    device.start(**REGISTERING)
    assert handler.register(timeout=20)["config"]["telemetry"] == "0"
    device.wait_for_log("app.registered")
    cloud.expect_no_publish(TELEMETRY, duration=1.5)


@pytest.mark.needs("exit")
def test_a_power_cut_at_any_flash_operation_keeps_the_domain_old_or_new(device, link, handler, cloud, tmp_path):
    """Version 12 kept, the cloud sends 13, and the power goes at the Nth
    program or erase of the flash, for each N the write of 13 makes. At
    the next start the device has 12 or 13, and takes 14."""
    kept = tmp_path / "kept.bin"
    device.start(**REGISTERING, flash_file=str(kept))
    handler.register(timeout=20)
    assert configure_telemetry(handler, "12", 1)["result"] == "applied"
    assert device.stop().code == 0
    device.wait_for_log("app.stopped")

    # Without a cut: how many operations the write of 13 makes.
    flash = tmp_path / "flash.bin"
    shutil.copyfile(kept, flash)
    device.start(**REGISTERING, flash_file=str(flash))
    device.wait_for_log("app.config", domain="telemetry", version="12", restored=True)
    handler.register(timeout=20)
    assert configure_telemetry(handler, "13", 2)["result"] == "applied"
    assert device.stop().code == 0
    ops = device.wait_for_log("app.stopped").get("flash_ops")
    assert 1 <= ops <= 20

    found = {}
    for cut in range(1, ops + 1):
        shutil.copyfile(kept, flash)
        device.start(**REGISTERING, flash_file=str(flash), flash_cut=cut)
        device.wait_for_log("app.config", domain="telemetry", version="12", restored=True)
        handler.register(timeout=20)
        handler.configure("telemetry", "13", {"enabled": True, "interval_s": 2})
        device.wait_for_exit(timeout=20, code=CUT_EXIT)

        device.start(**REGISTERING, flash_file=str(flash))
        restored = device.wait_for_log("app.config", domain="telemetry", restored=True)
        version = restored.get("version")
        assert (version, restored.get("every_ms")) in (("12", 1000), ("13", 2000)), cut
        assert handler.register(timeout=20)["config"]["telemetry"] == version
        assert configure_telemetry(handler, "14", 3)["result"] == "applied"   # the store goes on
        device.expect_no_log("store.formatted", duration=0)
        device.expect_no_log("store.failed", duration=0)
        assert device.stop().code == 0
        device.wait_for_log("app.stopped")
        found[cut] = version
    assert found[1] == "12" and found[ops] in ("12", "13"), found
