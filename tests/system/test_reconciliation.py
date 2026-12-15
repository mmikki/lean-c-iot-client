"""Configuration reconciliation (docs/config-reconciliation.md): iotc-ref
--register --recon, whose telemetry domain is the reconciliation module's,
against the PoC's cloud (poc/config-reconciliation/cloud.py), through
Mosquitto with the test-broker's access rules. The registration announces
the module and its limits; the domains travel in deterministic CBOR on
d2c/{serial}/cfg/<type> and c2d/{serial}/cfg/<type>, at QoS 0."""

from __future__ import annotations

import sys

from check_api import cbor_as_json, payload_validator
from conftest import ROOT, SERIAL, TELEMETRY

sys.path.insert(0, str(ROOT / "poc/config-reconciliation"))
import dcbor  # noqa: E402  the PoC's deterministic CBOR
from cloud import FETCHING, OK, REJECTED, UNKNOWN_BASE, Cloud  # noqa: E402
from recon import EMPTY, h  # noqa: E402

RECONCILING = ("--register", "--reg-ack-timeout", 1000, "--recon")
VALIDATORS = {}


def check(kind: str, msg: dict) -> None:
    """A message, either way, against its schema in api/schemas/recon/
    (api/asyncapi-recon.yaml): the test can't pass on one the contract
    doesn't allow."""
    name = f"recon/{kind.replace('/', '-')}.schema.json"
    if name not in VALIDATORS:
        VALIDATORS[name] = payload_validator(name)
    errors = [e.message for e in VALIDATORS[name].iter_errors(cbor_as_json(msg))]
    assert not errors, f"{name}: {errors} in {msg}"


class Bridge:
    """The PoC's cloud on the broker. What the device sends goes to
    Cloud.receive, one message at a time as the test takes it; what the
    cloud sends, its out queue, goes to the device, in deterministic CBOR.
    The cloud knows the device as the factory left it: every domain empty."""

    def __init__(self, mqtt):
        self.mqtt = mqtt
        self.cloud = Cloud()
        self.cloud.manufactured(SERIAL, "ref", None, {})

    @property
    def record(self):
        return self.cloud.devices[SERIAL]

    def send(self) -> None:
        while self.cloud.out:
            serial, kind, msg = self.cloud.out.pop(0)
            check(kind, msg)
            self.mqtt.publish(f"c2d/{serial}/cfg/{kind}", dcbor.encode(msg), qos=0)

    def take(self, kind: str, timeout: float = 10) -> dict:
        """The device's next message of this type, received by the cloud,
        and what the cloud answers sent."""
        message = self.mqtt.wait_for_publish(f"d2c/{SERIAL}/cfg/{kind}", timeout)
        assert message.qos == 0
        msg = dcbor.decode(message.payload)
        assert dcbor.encode(msg) == message.payload, "not deterministic CBOR"
        check(kind, msg)
        self.cloud.receive(SERIAL, kind, msg)
        self.send()
        return msg

    def desire(self, value: dict) -> None:
        self.cloud.desire(SERIAL, "telemetry", 1, value)
        self.send()


def registered(handler, bridge: Bridge) -> dict:
    """The registration, stored; the cloud takes its limits."""
    config = handler.register()["config"]
    bridge.cloud.registered(SERIAL, config)
    return config


def test_announces_its_limits_reports_its_domains_and_applies_a_change(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)  # a new device: the empty map
    assert registered(handler, bridge) == {
        "model": "recon", "domains": 16, "domain_bytes": 512, "local_edits": True, "audit_events": 32,
        "max_packet": 1920,
    }  # fmt: skip

    report = bridge.take("state")
    assert report["full"] is True
    assert report["domains"] == {"telemetry": {"schema": 1, "n": 0, "e": 0, "content": h(EMPTY)}}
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


def test_a_content_invalid_for_the_device_is_rejected_and_not_applied(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)
    registered(handler, bridge)
    bridge.take("state")

    bridge.desire({"enabled": True})  # without its interval
    report = bridge.take("state")
    assert report["rejected"] == 1
    assert report["domains"]["telemetry"]["n"] == 0
    assert bridge.record.status["telemetry"] == REJECTED
    device.wait_for_log("recon.refused", domain="telemetry")
    device.expect_no_log("app.recon_applied", duration=0.5)


def test_a_restart_applies_what_storage_kept_and_numbers_its_reports_higher(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    registered(handler, bridge)
    first = bridge.take("state")["seq"]
    bridge.desire({"enabled": True, "interval_s": 2})
    bridge.take("state")
    assert device.stop().code == 0

    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=2000)  # before it connects
    registered(handler, bridge)
    report = bridge.take("state")
    assert report["full"] is True
    assert report["seq"] > first + 1  # a new block of numbers at each start
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK


def test_a_cloud_without_the_content_fetches_it(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    registered(handler, bridge)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 3})
    bridge.take("state")
    assert device.stop().code == 0

    # Another cloud, which has neither the content nor its record.
    bridge = Bridge(cloud)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    registered(handler, bridge)
    bridge.take("state")
    assert bridge.record.status["telemetry"] == FETCHING
    content = bridge.take("content")
    assert content["domain"] == "telemetry" and content["schema"] == 1
    assert dcbor.decode(content["content"]) == {"enabled": True, "interval_s": 3}
    assert bridge.record.status["telemetry"] == UNKNOWN_BASE  # the content, but not the change that gave it
