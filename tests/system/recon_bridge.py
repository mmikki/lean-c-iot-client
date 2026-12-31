"""The PoC's cloud (poc/config-reconciliation/cloud.py) on the broker, for
the reconciliation tests of iotc-ref (tests/system/test_reconciliation.py)
and of the reference firmware (tests/firmware/test_recon.py). Every message
both ways is checked against its schema in api/schemas/recon/
(api/asyncapi-recon.yaml): a test can't pass on one the contract doesn't
allow."""

from __future__ import annotations

import hashlib
import sys
from pathlib import Path

from check_api import cbor_as_json, payload_validator

sys.path.insert(0, str(Path(__file__).parents[2] / "poc/config-reconciliation"))
import dcbor  # noqa: E402  the PoC's deterministic CBOR
from cloud import Cloud  # noqa: E402

VALIDATORS = {}


def digest(domains: dict) -> str:
    """The state's digest a registration carries (RCN-4; cloud guide,
    section 3), from a report's domains, as the cloud computes it."""
    entries = {name: [d["schema"], d["content"]] for name, d in domains.items()}
    return hashlib.sha256(dcbor.encode(entries)).digest()[:16].hex()


def check(kind: str, msg: dict) -> None:
    """A message, either way, against its schema."""
    name = f"recon/{kind.replace('/', '-')}.schema.json"
    if name not in VALIDATORS:
        VALIDATORS[name] = payload_validator(name)
    errors = [e.message for e in VALIDATORS[name].iter_errors(cbor_as_json(msg))]
    assert not errors, f"{name}: {errors} in {msg}"


def raw_change(mqtt, serial: str, fields: dict) -> None:
    """A change the PoC's cloud wouldn't make, still within the contract."""
    msg = {"v": 1, **fields}
    check("change", msg)
    mqtt.publish(f"c2d/{serial}/cfg/change", dcbor.encode(msg), qos=0)


def flood(mqtt, serial: str, count: int) -> None:
    """Changes of telemetry without a pause, each made for the state that the
    one before leaves, as only someone who knows the device's can: a device
    without a limit would store them all (CMD-4)."""
    for n in range(1, count + 1):
        raw_change(mqtt, serial, {"domain": "telemetry", "schema": 1, "n": n, "expect": [n - 1, 0],
                                  "content": dcbor.encode({"enabled": True, "interval_s": 100 + n})})  # fmt: skip


class Bridge:
    """The PoC's cloud on the broker. What the device sends goes to
    Cloud.receive, one message at a time as the test takes it; what the
    cloud sends, its out queue, goes to the device, in deterministic CBOR.
    The cloud knows the device as the factory left it: every domain empty."""

    def __init__(self, mqtt, serial: str):
        self.mqtt = mqtt
        self.serial = serial
        self.cloud = Cloud()
        self.cloud.manufactured(serial, "ref", None, {})

    @property
    def record(self):
        return self.cloud.devices[self.serial]

    def send(self) -> None:
        while self.cloud.out:
            serial, kind, msg = self.cloud.out.pop(0)
            check(kind, msg)
            self.mqtt.publish(f"c2d/{serial}/cfg/{kind}", dcbor.encode(msg), qos=0)

    def take(self, kind: str, timeout: float = 10) -> dict:
        """The device's next message of this type, received by the cloud,
        and what the cloud answers sent."""
        message = self.mqtt.wait_for_publish(f"d2c/{self.serial}/cfg/{kind}", timeout)
        assert message.qos == 0
        msg = dcbor.decode(message.payload)
        assert dcbor.encode(msg) == message.payload, "not deterministic CBOR"
        check(kind, msg)
        self.cloud.receive(self.serial, kind, msg)
        self.send()
        return msg

    def desire(self, value: dict, domain: str = "telemetry") -> None:
        self.cloud.desire(self.serial, domain, 1, value)
        self.send()

    def replace(self, value: dict, domain: str = "telemetry") -> None:
        """The operator's answer to a rejected change, which the cloud holds
        until someone decides: a new version."""
        self.cloud.resolve(self.serial, domain, "replace", value, by="operator")
        self.send()

    def registration(self, handler, timeout: float = 10) -> dict:
        """The registration, stored, the whole of it; the cloud takes its
        limits."""
        registration = handler.register(timeout)
        self.cloud.registered(self.serial, registration["config"])
        return registration

    def registered(self, handler, timeout: float = 10) -> dict:
        """The registration, stored; the cloud takes its limits."""
        return self.registration(handler, timeout)["config"]
