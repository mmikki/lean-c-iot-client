"""Step 14 (api-design.md, sections 24 and 25): registration and
configuration reconciliation in the reference firmware (TAG_REGISTER),
against the PoC's cloud, as tests/system/test_reconciliation.py checks
iotc-ref: here with the FreeRTOS PAL's store, LittleFS on QEMU's flash,
which a host file stands for (boards/mps2-an386/flash_file.c), at the
STM32C5's geometry. And what Linux can't show: a power cut at any program
or erase of the store, after which the device and the cloud reconcile to
what the cloud wants (CFG-6, RCN-14)."""

from __future__ import annotations

import contextlib
import copy
import itertools
import shutil
import ssl
import sys

import pytest
from recon_bridge import Bridge, flood
from system_conftest import ROOT, SERIAL, TELEMETRY, CloudHandler

from tiny_test_harness.mqtt import MqttClient

sys.path.insert(0, str(ROOT / "poc/config-reconciliation"))
import dcbor  # noqa: E402  the PoC's deterministic CBOR
from cloud import FETCHING, OK, REJECTED, UNKNOWN_BASE  # noqa: E402
from recon import EMPTY, h  # noqa: E402

pytestmark = pytest.mark.needs("host-flash")

CUT_EXIT = 75  # flash_file.h, FLASH_FILE_CUT_EXIT
# One registration a run: a resend, the ack being late, would be left for
# the next run's handler.register(), which would answer the stale one.
RECONCILING = {"register": 1, "reg_ack_timeout": 30000}


def start(device, flash, **settings):
    return device.start(**RECONCILING, flash_file=str(flash), **settings)


def stop(device) -> dict:
    """Stop it cleanly; its app.stopped, which counts the flash's
    operations."""
    assert device.stop().code == 0
    return device.wait_for_log("app.stopped")


def reconciled(bridge: Bridge, limit: int = 6) -> dict:
    """The device's reports, as the cloud takes them, until the cloud has
    nothing more to send: the last."""
    for _ in range(limit):
        report = bridge.take("state", timeout=20)
        if bridge.record.status["telemetry"] == OK and not bridge.record.pending:
            return report
    pytest.fail(f"not reconciled after {limit} reports: {bridge.record.status}")


def test_announces_its_limits_reports_its_domains_and_applies_a_change(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    start(device, tmp_path / "flash.bin")
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)  # a new device: the empty map
    registration = bridge.registration(handler, timeout=20)
    assert registration["serial"] == SERIAL
    assert registration["app"] == {"version": "1.0.0"}
    config = registration["config"]
    device.wait_for_log("app.registered")
    assert config["model"] == "recon" and config["domains"] == 16 and config["domain_bytes"] == 512

    report = bridge.take("state", timeout=20)
    assert report["full"] is True
    new = {"schema": 1, "n": 0, "e": 0, "content": h(EMPTY)}
    assert report["domains"] == {"debug": new, "mqtt": new, "telemetry": new}  # the client's own and the app's
    device.wait_for_log("recon.state", recon_state="online")

    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("recon.applied", domain="telemetry", schema=1)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    report = bridge.take("state")
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK and not bridge.record.pending
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()

    # From an hour to a second: not an hour from now.
    bridge.desire({"enabled": True, "interval_s": 3600})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=3600000)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    cloud.wait_for_publish(TELEMETRY, timeout=5)
    cloud.wait_for_publish(TELEMETRY, timeout=5)


def test_a_content_invalid_for_the_device_is_rejected_and_not_applied(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    start(device, tmp_path / "flash.bin")
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)
    bridge.registered(handler, timeout=20)
    bridge.take("state", timeout=20)

    bridge.desire({"enabled": True})  # without its interval
    report = bridge.take("state")
    assert report["rejected"] == 1
    assert report["domains"]["telemetry"]["n"] == 0
    assert bridge.record.status["telemetry"] == REJECTED
    device.wait_for_log("recon.refused", domain="telemetry")


def test_a_restart_applies_what_the_store_kept_and_a_new_cloud_fetches_it(device, link, handler, cloud, tmp_path):
    flash = tmp_path / "flash.bin"
    bridge = Bridge(cloud, SERIAL)
    start(device, flash)
    device.wait_for_log("store.formatted", bytes=256 * 1024)  # a new flash
    bridge.registered(handler, timeout=20)
    first = bridge.take("state", timeout=20)["seq"]
    bridge.desire({"enabled": True, "interval_s": 2})
    bridge.take("state")
    stop(device)
    assert flash.stat().st_size == 256 * 1024

    # Another cloud, which has neither the content nor its record.
    bridge = Bridge(cloud, SERIAL)
    start(device, flash)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=2000)  # before it connects
    bridge.registered(handler, timeout=20)
    report = bridge.take("state", timeout=20)
    assert report["full"] is True
    assert report["seq"] > first + 1  # a new block of numbers at each start
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == FETCHING
    content = bridge.take("content")
    assert dcbor.decode(content["content"]) == {"enabled": True, "interval_s": 2}
    assert bridge.record.status["telemetry"] == UNKNOWN_BASE  # the content, but not the change that gave it
    device.expect_no_log("store.formatted", duration=0)
    device.expect_no_log("store.failed", duration=0)


def test_a_failing_flash_leaves_the_device_reachable_with_its_configuration(device, link, handler, cloud, tmp_path):
    """A flash that takes no more writes: the device starts, with what the
    store has, and registers. It reports nothing under a number it can't
    keep; with a flash that works again, it goes on where it was."""
    flash = tmp_path / "flash.bin"
    bridge = Bridge(cloud, SERIAL)
    start(device, flash)
    bridge.registered(handler, timeout=20)
    seq = bridge.take("state", timeout=20)["seq"]
    bridge.desire({"enabled": True, "interval_s": 1})
    bridge.take("state")
    stop(device)

    start(device, flash, flash_fail=1)
    device.wait_for_log("recon.failed", recon_why="storage", level="error")
    device.wait_for_log("app.started")
    bridge.registered(handler, timeout=20)
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()  # its telemetry, every second as configured
    device.expect_no_log("recon.sent", duration=2)
    stop(device)

    start(device, flash)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    bridge.registered(handler, timeout=20)
    report = bridge.take("state", timeout=20)
    assert report["domains"]["telemetry"]["n"] == 1
    assert report["seq"] > seq
    assert bridge.record.status["telemetry"] == OK


def test_a_flood_of_changes_costs_the_flash_no_more_than_20(device, link, handler, cloud, tmp_path):
    """What the limit is for (CMD-4): 200 changes that a device without it
    would all store, and the flash has done as much as for the first 20."""
    ops = {}
    for count in (20, 200):
        start(device, tmp_path / f"flash-{count}.bin")
        Bridge(cloud, SERIAL).registered(handler, timeout=20)
        device.wait_for_log("recon.state", recon_state="online", timeout=20)   # not a report: the last run left some
        flood(cloud, SERIAL, count)
        device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=120000, timeout=20)
        if count > 20:
            device.wait_for_log("recon.ignored", recon_why="too_often", domain="telemetry")
        device.expect_no_log("recon.applied", duration=1)
        ops[count] = stop(device)["flash_ops"]
    assert ops[20] == ops[200] > 0, ops


def test_a_new_flash_that_takes_no_file_system_is_told_and_leaves_the_device_reachable(device, link, handler, cloud,
                                                                                       tmp_path):  # fmt: skip
    """The store can't be made, so the device has no records. It says so, and
    still connects and registers, for the cloud to see."""
    start(device, tmp_path / "flash.bin", flash_fail=1)
    assert device.wait_for_log("store.failed", level="error").get("error") < 0  # LittleFS's
    device.wait_for_log("recon.failed", recon_why="storage", level="error")
    handler.register(timeout=20)
    device.wait_for_log("app.registered")
    device.expect_no_log("store.formatted", duration=0)
    stop(device)


@pytest.fixture
def fresh_cloud(journal, broker, server_ca, other_ca):
    """A cloud of its own for each run, as the `cloud` fixture's: it sees
    only what the device sends after it connects, not what a run the power
    cut left unread."""
    with contextlib.ExitStack() as stack:
        count = itertools.count(1)

        def make() -> MqttClient:
            context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
            server_ca.configure_trust(context)
            other_ca.configure_trust(context)
            context.check_hostname = False
            server_ca.issue_cert("cloud", common_name="cloud").configure_cert(context)
            return stack.enter_context(MqttClient(journal, "localhost", broker.port, name=f"cloud-{next(count)}",
                                                  subscribe=["d2c/#"], ssl_context=context))  # fmt: skip

        yield make


@pytest.mark.needs("exit")
def test_a_power_cut_at_any_flash_operation_reconciles_to_what_the_cloud_wants(device, link, fresh_cloud, tmp_path):
    """Interval 2 applied and kept, by device and cloud. Then, from there,
    for each program or erase of the next run: the start, the registration
    and full report, the cloud wanting interval 3, with the power cut at
    that operation. At the next start, with the cloud as the cut left it,
    the device has interval 2 or 3, whole, and the two reconcile to 3.
    Only the first start formats the flash."""
    kept, flash = tmp_path / "kept.bin", tmp_path / "flash.bin"
    want_3 = {"enabled": True, "interval_s": 3}

    def run(path, cloud, **settings) -> tuple[Bridge, CloudHandler]:
        """A start, with a connection of its own to the PoC's cloud."""
        mqtt = fresh_cloud()
        bridge, handler = Bridge(mqtt, SERIAL), CloudHandler(mqtt)
        bridge.cloud = cloud
        start(device, path, **settings)
        device.wait_for_log("identity.opened", timeout=20)  # past what earlier runs logged
        return bridge, handler

    bridge, handler = run(kept, Bridge(None, SERIAL).cloud)
    bridge.registered(handler, timeout=20)
    bridge.take("state", timeout=20)
    bridge.desire({"enabled": True, "interval_s": 2})
    reconciled(bridge)
    stop(device)
    cloud_kept = copy.deepcopy(bridge.cloud)

    # Without a cut: how many operations the start makes, then the
    # registration and the report, then the change.
    shutil.copyfile(kept, flash)
    bridge, handler = run(flash, copy.deepcopy(cloud_kept))
    at_start = device.wait_for_log("app.started").get("flash_ops")
    bridge.registered(handler, timeout=20)
    reconciled(bridge)
    at_report = stop(device).get("flash_ops")
    shutil.copyfile(kept, flash)
    bridge, handler = run(flash, copy.deepcopy(cloud_kept))
    bridge.registered(handler, timeout=20)
    reconciled(bridge)
    bridge.desire(want_3)
    reconciled(bridge)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=3000)
    ops = stop(device).get("flash_ops")
    assert 1 <= at_start <= at_report < ops <= 40, (at_start, at_report, ops)

    found = {}
    for cut in range(1, ops + 1):
        shutil.copyfile(kept, flash)
        device.expected_unstarted += cut <= at_start
        bridge, handler = run(flash, copy.deepcopy(cloud_kept), flash_cut=cut)
        wanted = False
        if cut > at_start:
            bridge.registered(handler, timeout=20)
        if cut > at_report:
            reconciled(bridge)
            bridge.desire(want_3)
            wanted = True
        device.wait_for_exit(timeout=30, code=CUT_EXIT)

        bridge, handler = run(flash, bridge.cloud)  # the cloud as the cut left it
        applied = device.wait_for_log("app.recon_applied", domain="telemetry").get("every_ms")
        assert applied in (2000, 3000), cut
        bridge.registered(handler, timeout=20)
        report = reconciled(bridge)
        if not wanted:
            bridge.desire(want_3)
            report = reconciled(bridge)
        assert report["domains"]["telemetry"]["content"] == h(dcbor.encode(want_3)), cut
        if applied == 2000:
            device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=3000)
        stop(device)
        found[cut] = applied
    assert found[1] == 2000, found
    assert len(device.log_events("store.formatted")) == 1  # the first start's
    assert not device.log_events("store.failed")
