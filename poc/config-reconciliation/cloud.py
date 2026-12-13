"""The cloud: contents by (domain, schema, hash), each device's view and
desired configuration, drift and conflicts, the audit trail, and the
configuration management agent's decisions."""

from __future__ import annotations

import itertools
from dataclasses import dataclass, field

import dcbor
from recon import EMPTY, convert, h

# A domain's status in the cloud's view:
OK = "ok"                    # content is its base: the device has what it was given
DRIFTED = "drifted"          # local edits on the base (the draft, 2.6)
CONFLICT = "conflict"        # a change refused by if_match (2.5)
UNKNOWN_BASE = "unknown_base"    # a base the cloud doesn't have (2.7)
FETCHING = "fetching"        # content the cloud doesn't have yet, asked for
PENDING = "pending"          # a change sent, not yet answered

NEEDS_AGENT = {DRIFTED, CONFLICT, UNKNOWN_BASE}


@dataclass
class Record:
    serial: str
    product: str
    view: dict = field(default_factory=dict)       # domain -> the device's last report
    status: dict = field(default_factory=dict)     # domain -> a status above
    desired: dict = field(default_factory=dict)    # domain -> (schema, content)
    pending: dict = field(default_factory=dict)    # domain -> change id
    audit: dict = field(default_factory=dict)      # seq -> event
    lost: int = 0


class Cloud:
    def __init__(self):
        self.contents: dict[tuple[str, int, bytes], bytes] = {}
        self.profiles: dict[tuple[str, str], dict[str, tuple[int, bytes]]] = {}
        self.devices: dict[str, Record] = {}
        self.decisions: list[dict] = []
        self.out: list[tuple[str, dict]] = []
        self._ids = itertools.count(1)
        self.store(EMPTY)   # known in every schema
        self.empty_known = True

    # --- Contents and profiles -------------------------------------------------

    def store(self, content: bytes, domain: str | None = None, schema: int | None = None) -> bytes:
        key = h(content)
        if domain is not None:
            self.contents[(domain, schema, key)] = content
        return key

    def content(self, domain: str, schema: int, key: bytes) -> bytes | None:
        if key == h(EMPTY):
            return EMPTY
        return self.contents.get((domain, schema, key))

    def add_profile(self, product: str, name: str, values: dict[str, tuple[int, dict]]) -> dict[str, bytes]:
        encoded = {}
        for domain, (schema, value) in values.items():
            content = dcbor.encode(value)
            self.store(content, domain, schema)
            encoded[domain] = content
        self.profiles[(product, name)] = {d: (values[d][0], encoded[d]) for d in values}
        return encoded

    def manufactured(self, serial: str, product: str, profile: str | None, written: bool = True) -> None:
        """The factory tells the cloud about a device: the profile it
        should have, and whether the factory wrote it."""
        rec = self.devices.setdefault(serial, Record(serial, product))
        if profile is not None:
            rec.desired = dict(self.profiles[(product, profile)])

    def desire(self, serial: str, domain: str, schema: int, value: dict) -> None:
        """An operator's or a pipeline's change: what the device should
        have. Sent when the device's view allows it."""
        content = dcbor.encode(value)
        self.store(content, domain, schema)
        self.devices[serial].desired[domain] = (schema, content)
        self._reconcile(self.devices[serial], domain)

    # --- From devices ----------------------------------------------------------

    def receive(self, serial: str, msg: dict) -> None:
        rec = self.devices[serial]
        kind = msg["t"]
        if kind == "state":
            for domain, entry in msg["domains"].items():
                self._state(rec, domain, entry, msg.get("change"), msg.get("result"))
        elif kind == "content":
            domain = msg["domain"]
            if "missing" not in msg:
                self.store(msg["content"], domain, msg["schema"])
            self._classify(rec, domain)
        elif kind == "audit":
            for e in msg["events"]:
                rec.audit[e["seq"]] = e
            rec.lost = max(rec.lost, msg["lost"])
            self._send(serial, {"t": "audit_ack", "seq": max(rec.audit)})
        else:
            raise ValueError(kind)

    def _state(self, rec: Record, domain: str, entry: dict, change, result) -> None:
        prior = rec.view.get(domain)
        if "from" in entry and prior is not None:
            self._converted(rec, domain, entry)
        rec.view[domain] = entry
        if change is not None and rec.pending.get(domain) == change:
            del rec.pending[domain]
            if result != "applied":
                rec.status[domain] = CONFLICT
                return
        if rec.status.get(domain) == CONFLICT and change is None:
            return   # stays until the agent resolves it
        self._classify(rec, domain)

    def _converted(self, rec: Record, domain: str, entry: dict) -> None:
        """The device converted a domain in a firmware update: the cloud
        makes the same conversion of what it has (the draft, 2.7)."""
        old, new = entry["from"]["schema"], entry["schema"]
        before = self.content(domain, old, entry["from"]["content"])
        if before is not None:
            after = convert(domain, before, old, new)
            self.store(after, domain, new)
        if domain in rec.desired and rec.desired[domain][0] == old:
            after = convert(domain, rec.desired[domain][1], old, new)
            self.store(after, domain, new)
            rec.desired[domain] = (new, after)

    def _base_in_schema(self, domain: str, base: list, schema: int) -> bytes | None:
        """The base's hash in the content's schema, converting it if the
        device couldn't; None if the cloud doesn't have the base."""
        bschema, bkey = base
        content = self.content(domain, bschema, bkey)
        if content is None:
            return None
        if bschema != schema:
            content = convert(domain, content, bschema, schema)
            self.store(content, domain, schema)
        return h(content)

    def _classify(self, rec: Record, domain: str) -> None:
        entry = rec.view[domain]
        if domain in rec.pending:
            rec.status[domain] = PENDING
            return
        if self.content(domain, entry["schema"], entry["content"]) is None:
            rec.status[domain] = FETCHING
            self._send(rec.serial, {"t": "fetch", "domain": domain, "hash": entry["content"]})
            return
        base = self._base_in_schema(domain, entry["base"], entry["schema"])
        if base is None:
            rec.status[domain] = UNKNOWN_BASE
        elif base != entry["content"]:
            rec.status[domain] = DRIFTED
        else:
            rec.status[domain] = OK
            self._reconcile(rec, domain)

    def _reconcile(self, rec: Record, domain: str) -> None:
        """Send the desired content to a domain in step with its base."""
        if rec.status.get(domain) != OK or domain not in rec.desired or domain not in rec.view:
            return
        schema, content = rec.desired[domain]
        entry = rec.view[domain]
        if schema != entry["schema"] or h(content) == entry["content"]:
            return
        self._change(rec, domain, content)

    def _change(self, rec: Record, domain: str, content: bytes) -> None:
        change = next(self._ids)
        rec.pending[domain] = change
        rec.status[domain] = PENDING
        entry = rec.view[domain]
        self._send(rec.serial, {"t": "change", "id": change, "domain": domain, "schema": entry["schema"],
                                "if_match": entry["content"], "content": content})

    def _send(self, serial: str, msg: dict) -> None:
        self.out.append((serial, msg))

    # --- The agent's decisions (the draft, 2.6) ------------------------------------

    def resolve(self, serial: str, domain: str, how: str, value: dict | None = None, by: str = "agent") -> None:
        """adopt: the device's content becomes the managed version.
        revert: the device gets its base again. replace: a new version."""
        rec = self.devices[serial]
        entry = rec.view[domain]
        schema = entry["schema"]
        local = self.content(domain, schema, entry["content"])
        if how == "adopt":
            if local is None:
                raise ValueError("adopt needs the device's content")
            content = local
        elif how == "revert":
            base = self._base_in_schema(domain, entry["base"], schema)
            if base is None:
                raise ValueError("revert needs the base")
            content = self.content(domain, schema, base)
        elif how == "replace":
            content = dcbor.encode(value)
            self.store(content, domain, schema)
        else:
            raise ValueError(how)
        self.decisions.append({"serial": serial, "domain": domain, "how": how, "by": by,
                               "overrides": entry["content"]})
        rec.desired[domain] = (schema, content)
        self._change(rec, domain, content)

    # --- Views for the tests -----------------------------------------------------

    def needing_agent(self) -> list[tuple[str, str, str]]:
        return [(r.serial, d, s) for r in self.devices.values() for d, s in r.status.items() if s in NEEDS_AGENT]
