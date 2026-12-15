"""Configuration reconciliation (docs/config-reconciliation.md): iotc-ref
--register --recon, whose telemetry domain is the reconciliation module's,
against the PoC's cloud (poc/config-reconciliation/cloud.py), through
Mosquitto with the test-broker's access rules. The registration announces
the module and its limits; the domains travel in deterministic CBOR on
d2c/{serial}/cfg/<type> and c2d/{serial}/cfg/<type>, at QoS 0."""

from __future__ import annotations

import sys

from conftest import ROOT, SERIAL, TELEMETRY
from recon_bridge import Bridge

sys.path.insert(0, str(ROOT / "poc/config-reconciliation"))
import dcbor  # noqa: E402  the PoC's deterministic CBOR
from cloud import FETCHING, OK, REJECTED, UNKNOWN_BASE  # noqa: E402
from recon import EMPTY, h  # noqa: E402

RECONCILING = ("--register", "--reg-ack-timeout", 1000, "--recon")


def test_announces_its_limits_reports_its_domains_and_applies_a_change(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)  # a new device: the empty map
    assert bridge.registered(handler) == {
        "model": "recon", "domains": 16, "domain_bytes": 512, "local_edits": True, "audit_events": 32,
        "max_packet": 1920,
    }  # fmt: skip

    report = bridge.take("state")
    assert report["full"] is True
    new = {"schema": 1, "n": 0, "e": 0, "content": h(EMPTY)}
    assert report["domains"] == {"debug": new, "mqtt": new, "telemetry": new}  # the client's own and the app's
    device.wait_for_log("recon.state", recon_state="online")
    device.wait_for_log("recon.sent", msg="state", queued=True)
    assert bridge.record.status["telemetry"] == OK

    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("recon.received", msg="change")
    device.wait_for_log("recon.applied", domain="telemetry", schema=1)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    report = bridge.take("state")
    assert "full" not in report
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK and not bridge.record.pending
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()


def test_the_client_s_own_domains_set_its_log_levels_and_its_next_connection(
    device, link, mqtt_proxy, handler, cloud, tmp_path
):
    """debug and mqtt, the simple model's settings and limits in CBOR: the
    log levels now, the keep-alive from the next connection, both kept."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")

    bridge.desire({"keep_alive_s": 300}, domain="mqtt")
    device.wait_for_log("recon.applied", domain="mqtt", schema=1)
    assert bridge.take("state")["domains"]["mqtt"]["n"] == 1
    bridge.desire({"keep_alive_s": 29}, domain="mqtt")  # under the limit
    assert bridge.take("state")["rejected"] == 2  # the change's number
    device.wait_for_log("recon.refused", domain="mqtt")

    bridge.desire({"level": {"recon": "warn"}}, domain="debug")
    device.wait_for_log("recon.applied", domain="debug", schema=1)  # logged before the new levels
    assert bridge.take("state")["domains"]["debug"]["n"] == 1
    bridge.desire({"enabled": True, "interval_s": 1})
    device.expect_no_log("recon.applied", duration=2)  # recon's info, off now
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    assert bridge.record.status["debug"] == OK
    assert bridge.record.status["mqtt"] == REJECTED  # its last desire; the device keeps 300
    assert device.stop().code == 0

    device.start(*RECONCILING, "--state-dir", tmp_path)
    mqtt_proxy.wait_for_packet("CONNECT", sender="client", where={"keep_alive": 300})


def test_a_content_invalid_for_the_device_is_rejected_and_not_applied(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)
    bridge.registered(handler)
    bridge.take("state")

    bridge.desire({"enabled": True})  # without its interval
    report = bridge.take("state")
    assert report["rejected"] == 1
    assert report["domains"]["telemetry"]["n"] == 0
    assert bridge.record.status["telemetry"] == REJECTED
    device.wait_for_log("recon.refused", domain="telemetry")
    device.expect_no_log("app.recon_applied", duration=0.5)


def test_a_restart_applies_what_storage_kept_and_numbers_its_reports_higher(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    first = bridge.take("state")["seq"]
    bridge.desire({"enabled": True, "interval_s": 2})
    bridge.take("state")
    assert device.stop().code == 0

    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=2000)  # before it connects
    bridge.registered(handler)
    report = bridge.take("state")
    assert report["full"] is True
    assert report["seq"] > first + 1  # a new block of numbers at each start
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK


def test_a_cloud_without_the_content_fetches_it(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 3})
    bridge.take("state")
    assert device.stop().code == 0

    # Another cloud, which has neither the content nor its record.
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    assert bridge.record.status["telemetry"] == FETCHING
    content = bridge.take("content")
    assert content["domain"] == "telemetry" and content["schema"] == 1
    assert dcbor.decode(content["content"]) == {"enabled": True, "interval_s": 3}
    assert bridge.record.status["telemetry"] == UNKNOWN_BASE  # the content, but not the change that gave it
