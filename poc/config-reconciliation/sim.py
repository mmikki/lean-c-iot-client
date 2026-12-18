"""The world: a cloud, devices, a factory, a technician's tool, and the
transport between them. Every message crosses as deterministic CBOR and
is decoded by the checker, so the sizes are real ones."""

from __future__ import annotations

import os
import random
from collections import defaultdict
from dataclasses import dataclass

import dcbor
from cloud import Cloud, NEEDS_AGENT, OK
from device import Device

# RECON_DEVICE=c runs the C spike's device (c/, cdevice.py) in place of device.py's.
if os.environ.get("RECON_DEVICE") == "c":
    from cdevice import CDevice as Device   # noqa: F811
from recon import Limits, LicensingServer, licence_verifier, h

FIRMWARE_1 = {"telemetry": 1, "fwd": 1, "mqtt": 1, "debug": 1}
PRODUCT = "gateway"

DEFAULTS = {
    "telemetry": (1, {"enabled": True, "interval_s": 60}),
    "fwd": (1, {"rules": [{"name": "sensors", "dir": "up", "from": "cloud/out/sensors/#",
                           "to": "sensors/", "qos": 1}]}),
    "mqtt": (1, {"keep_alive_s": 60, "backoff_min_ms": 1000, "backoff_max_ms": 60000, "refused_delay_s": 600}),
    "debug": (1, {"level": 3}),
}


RESEND_S = 10   # the resend timers' period, device and cloud


def life(world: "World", serial: str) -> dict:
    """The device's life as its reports carry it, for a test's own copy
    of one: the C device has one (the draft, 2.3), device.py none."""
    known = world.cloud.devices[serial].life
    return {"life": known} if known is not None else {}


@dataclass
class Faults:
    """The transport's faults, as probabilities. Every message is QoS 0,
    acknowledged by the application, as in the simple model: a message
    may be lost, and nothing is queued for an offline device; a resend may
    come twice, and a copy after newer messages. The cloud's database
    write may fail, and then nothing is acknowledged. A restart loses what
    was only in RAM."""
    duplicate: float = 0.0        # each delivered message comes again, later
    loss: float = 0.0             # each message is lost on its way
    db_failure: float = 0.0       # the cloud fails to record a message from a device


class World:
    def __init__(self, audit_capacity: int = 32, faults: Faults | None = None, seed: int | None = None,
                 limits: Limits | None = None):
        self.faults = faults or Faults()
        self.failing_writes = 0   # the cloud's next database writes that fail, for tests and diagrams
        self.trace: list | None = None   # a list to record into, for diagrams
        self.rng = random.Random(seed)
        # In flight, as (the topic's message type, the payload's bytes):
        self.up: dict[str, list[tuple[str, bytes]]] = defaultdict(list)     # device to cloud
        self.down: dict[str, list[tuple[str, bytes]]] = defaultdict(list)   # cloud to device
        self.now = 1_800_000_000
        self.cloud = Cloud()
        self.licensing = LicensingServer()
        self.devices: dict[str, Device] = {}
        self.limits = limits or Limits(audit_events=audit_capacity)   # each device's, unless given
        self.sizes: dict[str, list[int]] = defaultdict(list)
        self.cloud.add_profile(PRODUCT, "default", DEFAULTS)

    # --- The factory -------------------------------------------------------------

    def manufacture(self, serial: str, write: bool = True, profile: str = "default",
                    firmware: dict | None = None, own: dict[str, dict] | None = None,
                    limits: Limits | None = None, product: str = PRODUCT) -> Device:
        """The factory writes the profile, or nothing (the draft, 2.4), and
        the device's own contents, such as its calibration; it tells the
        cloud which profile the device should have, and what it wrote."""
        limits = limits or self.limits
        verifier = licence_verifier(self.licensing.public) if limits.local_edits else None
        dev = Device(serial, firmware or FIRMWARE_1, verifier, limits)
        values = self.cloud.profiles[(product, profile)]
        written = {d: c for d, (_, c) in values.items()} if write else {}
        own_encoded = {d: dcbor.encode(v) for d, v in (own or {}).items()}
        dev.manufacture({**written, **own_encoded})
        self.cloud.manufactured(serial, product, profile,
                                {d: (dev.firmware[d], c) for d, c in {**written, **own_encoded}.items()
                                 if d in dev.firmware}, own=tuple(own_encoded))
        self.devices[serial] = dev
        return dev

    # --- The technician's tool ------------------------------------------------------

    def licence(self, serial: str, domains: list[str], valid_s: int = 3600, licence_id: str = "lic-1") -> bytes:
        return self.licensing.issue(licence_id, serial, domains, self.now + valid_s)

    def edit(self, serial: str, domain: str, value: dict, licence: bytes | None = None,
             reason: int | None = None) -> str:
        licence = licence or self.licence(serial, [domain])
        self.note("technician", serial, f"edit {domain}")
        result = self.devices[serial].local_edit(domain, dcbor.encode(value), licence, self.now, reason)
        self.run()
        return result

    # --- The transport ---------------------------------------------------------------

    def connect(self, serial: str) -> None:
        self.note("link", serial, "connected")
        self.devices[serial].connect()
        self.run()

    def disconnect(self, serial: str) -> None:
        """The connection drops: at QoS 0, what is in flight either way is
        lost. The device's full report at its return covers it."""
        self.note("link", serial, "disconnected")
        self.devices[serial].disconnect()
        self.up[serial].clear()
        self.down[serial].clear()

    def restart(self, serial: str) -> None:
        """The device restarts: its RAM is gone, its storage stays."""
        self.note("link", serial, "restart")
        self.devices[serial].restart()
        self.up[serial].clear()
        self.down[serial].clear()

    def _collect(self) -> None:
        for serial, dev in self.devices.items():
            while dev.out:
                kind, msg = dev.out.pop(0)
                if not self._registered(serial, kind, msg):
                    self.up[serial].append((kind, self._encode("up", kind, msg)))
        while self.cloud.out:
            serial, kind, msg = self.cloud.out.pop(0)
            wire = self._encode("down", kind, msg)
            if self.devices[serial].online:
                self.down[serial].append((kind, wire))   # else nothing holds it, at QoS 0

    def tick(self) -> bool:
        """The resend timers fire, on the devices and in the cloud, for the
        devices online. False if nothing was waiting for an answer."""
        self.now += RESEND_S
        sent = False
        for serial in self._online():
            if self.devices[serial].resend():
                sent = True
            if self.cloud.resend(serial):
                sent = True
        if sent:
            self.note("link", "", "resend timers")
        return sent

    def _encode(self, direction: str, kind: str, msg: dict) -> bytes:
        """The payload, as deterministic CBOR; its type is in the topic. The
        sizes are the payloads', without the topic."""
        wire = dcbor.encode(msg)
        self.sizes[f"{direction}.{kind}"].append(len(wire))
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
        kind, wire = queue.pop(0)
        if self.rng.random() < self.faults.loss:
            return True
        if self.rng.random() < self.faults.duplicate:
            queue.insert(self.rng.randint(0, len(queue)), (kind, wire))   # again, maybe after newer ones
        if direction == "up":
            self._to_cloud(serial, kind, wire)
        else:
            self._to_device(serial, kind, wire)
        return True

    def run(self, limit: int = 100_000) -> None:
        """Until quiet, and nothing waits for an answer: the resend timers
        fire whenever the transport is quiet."""
        if not self._faulty():
            return self._sweep()
        for _ in range(limit):
            if not self.step() and not self.tick():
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
                    self._to_device(serial, *queued.pop(0))
                    moved = True
                sent = self.up.get(serial)
                while sent:
                    self._to_cloud(serial, *sent.pop(0))
                    moved = True
                while dev.out:
                    kind, msg = dev.out.pop(0)
                    if not self._registered(serial, kind, msg):
                        self._to_cloud(serial, kind, self._encode("up", kind, msg))
                    moved = True
            while self.cloud.out:
                serial, kind, msg = self.cloud.out.pop(0)
                wire = self._encode("down", kind, msg)
                if self.devices[serial].online:
                    self._to_device(serial, kind, wire)
                moved = True
            if not moved and not self.tick():
                return
        raise AssertionError("never quiet")

    # --- The trace, for sequence diagrams (diagrams.py) ------------------------------

    def _registered(self, serial: str, kind: str, msg: dict) -> bool:
        """The simple model's registration, with the limits in its config
        section (the draft, 2.11): its own module, reliable on its own, so
        not simulated here: taken as delivered, before the full report."""
        if kind != "register":
            return False
        self.cloud.registered(serial, msg["config"])
        self.devices[serial].answered()   # stored: the content on trial passes (step 19)
        return True

    def _to_cloud(self, serial: str, kind: str, wire: bytes) -> None:
        msg = dcbor.decode(wire)
        if self.failing_writes or self.rng.random() < self.faults.db_failure:
            self.failing_writes = max(0, self.failing_writes - 1)
            if self.trace is not None:
                self.trace.append(("up", serial, (kind, msg), len(wire)))
                self.trace.append(("cloud", serial, "database: write failed, not acknowledged", 0))
            return
        before = dict(self.cloud.devices[serial].status)
        self.cloud.receive(serial, kind, msg)
        if self.trace is not None:
            self.trace.append(("up", serial, (kind, msg), len(wire)))
            after = self.cloud.devices[serial].status
            for domain, status in after.items():
                if before.get(domain) != status:
                    self.trace.append(("cloud", serial, f"{domain}: {status}", 0))

    def _to_device(self, serial: str, kind: str, wire: bytes) -> None:
        msg = dcbor.decode(wire)
        if self.trace is not None:
            self.trace.append(("down", serial, (kind, msg), len(wire)))
        self.devices[serial].receive(kind, msg)

    def note(self, who: str, serial: str, text: str) -> None:
        """An action outside the messages: a technician, an operator, the
        agent, a connection."""
        if self.trace is not None:
            self.trace.append((who, serial, text, 0))

    def _faulty(self) -> bool:
        return self.faults.duplicate > 0 or self.faults.loss > 0 or self.faults.db_failure > 0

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
                assert view == entry, ("view", serial, domain)
                assert rec.status[domain] == OK, ("status", serial, domain, rec.status[domain])
                # 4: the cloud has what it claims.
                assert self.cloud.content(domain, entry["schema"], entry["content"]) is not None, \
                    ("content", serial, domain)
            # 3: the audit: received events and counted gaps cover every
            # edit; a device without an audit queue sends none.
            if audit:
                expected = dev.flash["edits"] if dev.limits.audit_events else 0
                assert len(rec.audit) + rec.lost == expected, \
                    ("audit", serial, len(rec.audit), rec.lost, dev.flash["edits"])

    def _online(self) -> set[str]:
        return {s for s, d in self.devices.items() if d.online}

    def needing_agent(self):
        return self.cloud.needing_agent()

    def desire(self, serial: str, domain: str, value: dict, schema: int | None = None) -> None:
        schema = schema or self.devices[serial].flash["domains"][domain]["schema"]
        self.note("operator", serial, f"wants {domain} {value}")
        self.cloud.desire(serial, domain, schema, value)
        self.run()

    def resolve(self, serial: str, domain: str, how: str, value: dict | None = None) -> None:
        self.note("agent", serial, f"{how} {domain}")
        self.cloud.resolve(serial, domain, how, value)
        self.run()

    def content_of(self, serial: str, domain: str) -> dict:
        return dcbor.decode(self.devices[serial].flash["domains"][domain]["content"])

    def hash_of(self, serial: str, domain: str) -> bytes:
        return h(self.devices[serial].flash["domains"][domain]["content"])
