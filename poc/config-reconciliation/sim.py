"""The world: a cloud, devices, a factory, a technician's tool, and the
transport between them. Every message crosses as deterministic CBOR and
is decoded by the checker, so the sizes are real ones."""

from __future__ import annotations

import random
from collections import defaultdict
from dataclasses import dataclass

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


@dataclass
class Faults:
    """Phase 2's faults, as probabilities. MQTT's QoS 1 is at least once:
    a message may come twice, and a copy may come after newer messages.
    A persistent session may expire while the device is away, and its
    queued messages with it. A restart loses what was only in RAM."""
    duplicate: float = 0.0        # each delivered message comes again, later
    session_expiry: float = 0.0   # at each disconnection, the queued messages go


class World:
    def __init__(self, audit_capacity: int = 32, faults: Faults | None = None, seed: int | None = None):
        self.faults = faults or Faults()
        self.rng = random.Random(seed)
        self.up: dict[str, list[bytes]] = defaultdict(list)       # device to cloud, in flight
        self.down: dict[str, list[bytes]] = defaultdict(list)     # cloud to device: in flight, or queued
        self.now = 1_800_000_000
        self.cloud = Cloud()
        self.licensing = LicensingServer()
        self.devices: dict[str, Device] = {}
        self.audit_capacity = audit_capacity
        self.sizes: dict[str, list[int]] = defaultdict(list)
        self.cloud.add_profile(PRODUCT, "default", DEFAULTS)

    # --- The factory -------------------------------------------------------------

    def manufacture(self, serial: str, write: bool = True, profile: str = "default",
                    firmware: dict | None = None, own: dict[str, dict] | None = None) -> Device:
        """The factory writes the profile, or nothing (the draft, 2.4), and
        the device's own contents, such as its calibration; it tells the
        cloud which profile the device should have, and what it wrote."""
        dev = Device(serial, firmware or FIRMWARE_1, self.licensing.public, self.audit_capacity)
        values = self.cloud.profiles[(PRODUCT, profile)]
        written = {d: c for d, (_, c) in values.items()} if write else {}
        own_encoded = {d: dcbor.encode(v) for d, v in (own or {}).items()}
        dev.manufacture({**written, **own_encoded})
        self.cloud.manufactured(serial, PRODUCT, profile,
                                {d: (dev.firmware[d], c) for d, c in own_encoded.items()})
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
        self.devices[serial].connect()
        self.run()

    def disconnect(self, serial: str) -> None:
        """The connection drops: what is in flight to the cloud is resent
        after the reconnection (QoS 1); the session's queue waits, unless
        it expires."""
        self.devices[serial].disconnect()
        if self.rng.random() < self.faults.session_expiry:
            self.down[serial].clear()

    def restart(self, serial: str) -> None:
        """The device restarts: its RAM is gone, its storage stays."""
        self.devices[serial].disconnect()
        self.devices[serial].out.clear()
        self.up[serial].clear()
        if self.rng.random() < self.faults.session_expiry:
            self.down[serial].clear()

    def _collect(self) -> None:
        for serial, dev in self.devices.items():
            while dev.out:
                msg = dev.out.pop(0)
                self.up[serial].append(self._encode("up." + msg["t"], msg))
        while self.cloud.out:
            serial, msg = self.cloud.out.pop(0)
            self.down[serial].append(self._encode("down." + msg["t"], msg))

    def _encode(self, kind: str, msg: dict) -> bytes:
        wire = dcbor.encode(msg)
        self.sizes[kind].append(len(wire))
        return wire

    def step(self) -> bool:
        """Deliver one message, from a queue of an online device: the first
        one without faults, a random one with them. False when quiet."""
        self._collect()
        queues = [(s, q, d) for s, dev in self.devices.items() if dev.online
                  for q, d in ((self.up[s], "up"), (self.down[s], "down")) if q]
        if not queues:
            return False
        serial, queue, direction = self.rng.choice(queues) if self._faulty() else queues[0]
        wire = queue.pop(0)
        if self.rng.random() < self.faults.duplicate:
            queue.insert(self.rng.randint(0, len(queue)), wire)   # again, maybe after newer ones
        if direction == "up":
            self.cloud.receive(serial, dcbor.decode(wire))
        else:
            self.devices[serial].receive(dcbor.decode(wire))
        return True

    def run(self, limit: int = 100_000) -> None:
        if not self._faulty():
            return self._sweep()
        for _ in range(limit):
            if not self.step():
                return
        raise AssertionError("never quiet")

    def _sweep(self) -> None:
        """Without faults: every message in order, devices first, then the
        cloud, until quiet. One pass over the fleet at a time, for
        thousands of devices."""
        for _ in range(10_000):
            moved = False
            for serial, dev in self.devices.items():
                if not dev.online:
                    continue
                queued = self.down.get(serial)
                while queued:
                    dev.receive(dcbor.decode(queued.pop(0)))
                    moved = True
                sent = self.up.get(serial)
                while sent:
                    self.cloud.receive(serial, dcbor.decode(sent.pop(0)))
                    moved = True
                while dev.out:
                    msg = dev.out.pop(0)
                    self.cloud.receive(serial, dcbor.decode(self._encode("up." + msg["t"], msg)))
                    moved = True
            while self.cloud.out:
                serial, msg = self.cloud.out.pop(0)
                wire = self._encode("down." + msg["t"], msg)
                if self.devices[serial].online:
                    self.devices[serial].receive(dcbor.decode(wire))
                else:
                    self.down[serial].append(wire)
                moved = True
            if not moved:
                return
        raise AssertionError("never quiet")

    def _faulty(self) -> bool:
        return self.faults.duplicate > 0 or self.faults.session_expiry > 0

    # --- The invariants (the PoC's README, section 4) -----------------------------------

    def check(self, settled: bool = True, audit: bool = True) -> None:
        """2 always; 1, 3 and 4 once settled: every device online, the
        transport quiet, nothing waiting for the agent."""
        for serial, dev in self.devices.items():
            rec = self.cloud.devices[serial]
            # 2: no silent overwrite: every overwritten local edit was decided.
            for domain, local in dev.flash["overwrote"]:
                assert any(d["serial"] == serial and d["domain"] == domain and d["overrides"] == local
                           for d in self.cloud.decisions), ("overwrite", serial, domain)
            if not (settled and dev.online):
                continue
            for domain in dev.flash["domains"]:
                entry = dev.entry(domain)
                view = rec.view[domain]
                # 1: convergence.
                assert {k: view[k] for k in ("schema", "content", "base")} == \
                       {k: entry[k] for k in ("schema", "content", "base")}, ("view", serial, domain)
                assert rec.status[domain] == OK, ("status", serial, domain, rec.status[domain])
                # 4: the cloud has what it claims.
                assert self.cloud.content(domain, entry["schema"], entry["content"]) is not None, \
                    ("content", serial, domain)
            # 3: the audit: received events and counted gaps cover every edit.
            if audit:
                assert len(rec.audit) + rec.lost == dev.flash["edits"], \
                    ("audit", serial, len(rec.audit), rec.lost, dev.flash["edits"])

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
