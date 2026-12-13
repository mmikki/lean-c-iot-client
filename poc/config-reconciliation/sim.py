"""The world: a cloud, devices, a factory, a technician's tool, and the
transport between them. Every message crosses as deterministic CBOR and
is decoded by the checker, so the sizes are real ones."""

from __future__ import annotations

from collections import defaultdict

import dcbor
from cloud import Cloud, NEEDS_AGENT, OK
from device import Device
from recon import LicensingServer, h

FIRMWARE_1 = {"telemetry": 1, "fwd": 1, "mqtt": 1, "debug": 1}
PRODUCT = "gateway"

DEFAULTS = {
    "telemetry": (1, {"enabled": True, "interval_s": 60}),
    "fwd": (1, {"rules": [{"name": "sensors", "dir": "up", "from": "cloud/out/sensors/#",
                           "to": "sensors/", "qos": 1}]}),
    "mqtt": (1, {"keep_alive_s": 60, "backoff_min_ms": 1000, "backoff_max_ms": 60000, "refused_delay_s": 600}),
    "debug": (1, {"level": 3}),
}


class World:
    def __init__(self, audit_capacity: int = 32):
        self.now = 1_800_000_000
        self.cloud = Cloud()
        self.licensing = LicensingServer()
        self.devices: dict[str, Device] = {}
        self.audit_capacity = audit_capacity
        self.queued: dict[str, list[bytes]] = defaultdict(list)   # to each device, while offline
        self.sizes: dict[str, list[int]] = defaultdict(list)
        self.cloud.add_profile(PRODUCT, "default", DEFAULTS)

    # --- The factory -------------------------------------------------------------

    def manufacture(self, serial: str, write: bool = True, profile: str = "default",
                    firmware: dict | None = None) -> Device:
        """The factory writes the profile, or nothing (the draft, 2.4), and
        tells the cloud which profile the device should have."""
        dev = Device(serial, firmware or FIRMWARE_1, self.licensing.public, self.audit_capacity)
        values = self.cloud.profiles[(PRODUCT, profile)]
        dev.manufacture({d: c for d, (_, c) in values.items()} if write else None)
        self.cloud.manufactured(serial, PRODUCT, profile)
        self.devices[serial] = dev
        return dev

    # --- The technician's tool ------------------------------------------------------

    def licence(self, serial: str, domains: list[str], valid_s: int = 3600, licence_id: str = "lic-1") -> bytes:
        return self.licensing.issue(licence_id, serial, domains, self.now + valid_s)

    def edit(self, serial: str, domain: str, value: dict, licence: bytes | None = None) -> str:
        licence = licence or self.licence(serial, [domain])
        result = self.devices[serial].local_edit(domain, dcbor.encode(value), licence, self.now)
        self.run()
        return result

    # --- The transport ---------------------------------------------------------------

    def connect(self, serial: str) -> None:
        dev = self.devices[serial]
        dev.connect()
        self.run()
        for wire in self.queued.pop(serial, []):   # a persistent session's messages
            dev.receive(dcbor.decode(wire))
        self.run()

    def disconnect(self, serial: str) -> None:
        self.devices[serial].disconnect()

    def run(self) -> None:
        """Deliver until quiet: in order, nothing lost (phase 1)."""
        while True:
            moved = False
            for serial, dev in self.devices.items():
                while dev.out:
                    msg = dev.out.pop(0)
                    self.cloud.receive(serial, self._wire("up." + msg["t"], msg))
                    moved = True
            while self.cloud.out:
                serial, msg = self.cloud.out.pop(0)
                wire = dcbor.encode(msg)
                self.sizes["down." + msg["t"]].append(len(wire))
                if self.devices[serial].online:
                    self.devices[serial].receive(dcbor.decode(wire))
                else:
                    self.queued[serial].append(wire)
                moved = True
            if not moved:
                return

    def _wire(self, kind: str, msg: dict) -> dict:
        wire = dcbor.encode(msg)
        self.sizes[kind].append(len(wire))
        return dcbor.decode(wire)

    # --- The invariants (the PoC's README, section 4) -----------------------------------

    def check(self, settled: bool = True) -> None:
        for serial, dev in self.devices.items():
            rec = self.cloud.devices[serial]
            for domain in dev.flash["domains"]:
                entry = dev.entry(domain)
                # 4: the cloud has what it claims.
                if serial in self._online() and rec.status.get(domain) not in ("fetching", "unknown_base"):
                    assert self.cloud.content(domain, entry["schema"], entry["content"]) is not None, (serial, domain)
                # 1: convergence, once online and nothing waits for the agent.
                if settled and dev.online:
                    view = rec.view[domain]
                    assert {k: view[k] for k in ("schema", "content", "base")} == \
                           {k: entry[k] for k in ("schema", "content", "base")}, (serial, domain)
                    assert rec.status[domain] == OK, (serial, domain, rec.status[domain])
            # 2: no silent overwrite: every overwritten local edit was decided.
            for domain, local in dev.flash["overwrote"]:
                assert any(d["serial"] == serial and d["domain"] == domain and d["overrides"] == local
                           for d in self.cloud.decisions), (serial, domain)
            # 3: the audit: received events and counted gaps cover every edit.
            if dev.online:
                assert len(rec.audit) + rec.lost == dev.flash["edits"], (serial, len(rec.audit), rec.lost)

    def _online(self) -> set[str]:
        return {s for s, d in self.devices.items() if d.online}

    def needing_agent(self):
        return self.cloud.needing_agent()

    def desire(self, serial: str, domain: str, value: dict, schema: int | None = None) -> None:
        schema = schema or self.devices[serial].flash["domains"][domain]["schema"]
        self.cloud.desire(serial, domain, schema, value)
        self.run()

    def resolve(self, serial: str, domain: str, how: str, value: dict | None = None) -> None:
        self.cloud.resolve(serial, domain, how, value)
        self.run()

    def content_of(self, serial: str, domain: str) -> dict:
        return dcbor.decode(self.devices[serial].flash["domains"][domain]["content"])

    def hash_of(self, serial: str, domain: str) -> bytes:
        return h(self.devices[serial].flash["domains"][domain]["content"])
