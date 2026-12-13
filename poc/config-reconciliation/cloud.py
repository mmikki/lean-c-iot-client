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
CONFLICT = "conflict"        # a change met local edits (2.5)
UNKNOWN_BASE = "unknown_base"    # a base the cloud never delivered (2.7)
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
    pending: dict = field(default_factory=dict)    # domain -> the change sent: id, n, expect, content
    seq: dict = field(default_factory=dict)        # domain -> the newest report applied
    n: dict = field(default_factory=dict)          # domain -> the last change's number
    audit: dict = field(default_factory=dict)      # seq -> event
    lost: int = 0


class Cloud:
    def __init__(self):
        self.contents: dict[tuple[str, int, bytes], bytes] = {}
        # What the cloud or the factory delivered, or converted from that:
        # a base must be one of these. Contents learned from devices aren't.
        self.delivered: set[tuple[str, int, bytes]] = set()
        self.profiles: dict[tuple[str, str], dict[str, tuple[int, bytes]]] = {}
        self.devices: dict[str, Record] = {}
        self.decisions: list[dict] = []
        self.out: list[tuple[str, dict]] = []
        self._ids = itertools.count(1)
        self.stale = 0   # late copies of older reports, ignored

    # --- Contents and profiles -------------------------------------------------

    def store(self, content: bytes, domain: str, schema: int, delivered: bool = True) -> bytes:
        key = h(content)
        self.contents[(domain, schema, key)] = content
        if delivered:
            self.delivered.add((domain, schema, key))
        return key

    def was_delivered(self, domain: str, schema: int, key: bytes) -> bool:
        return key == h(EMPTY) or (domain, schema, key) in self.delivered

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

    def manufactured(self, serial: str, product: str, profile: str | None,
                     own: dict[str, tuple[int, bytes]] | None = None) -> None:
        """The factory tells the cloud about a device: the profile it
        should have, and the per-device contents it wrote, such as a
        calibration, which are delivered too."""
        rec = self.devices.setdefault(serial, Record(serial, product))
        if profile is not None:
            rec.desired = dict(self.profiles[(product, profile)])
        for domain, (schema, content) in (own or {}).items():
            self.store(content, domain, schema)
            rec.desired[domain] = (schema, content)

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
            # 1. received; 2. recorded, with what it leads to; 3. the write
            # succeeded (the simulation drops a message whose write fails,
            # before this); 4. then acknowledged. A report already recorded,
            # or older than one, is acknowledged too: the device resends
            # until it has the acknowledgement.
            # What the report leads to, such as a fetch or a change, follows
            # the acknowledgement.
            first = len(self.out)
            for domain, entry in msg["domains"].items():
                self._state(rec, domain, entry, msg["seq"], msg.get("full", False))
            self.out.insert(first, (serial, {"t": "state_ack", "seq": msg["seq"]}))
        elif kind == "content":
            domain = msg["domain"]
            self.store(msg["content"], domain, msg["schema"], delivered=False)
            self._classify(rec, domain)
        elif kind == "audit":
            for e in msg["events"]:
                rec.audit[e["seq"]] = e
            rec.lost = max(rec.lost, msg["lost"])
            self._send(serial, {"t": "audit_ack", "seq": max(rec.audit)})
        else:
            raise ValueError(kind)

    def _state(self, rec: Record, domain: str, entry: dict, seq: int, full: bool) -> None:
        """Judged by the state, not by the change's answer, which may be
        lost: what the device has says whether a change was applied."""
        if seq <= rec.seq.get(domain, 0):
            self.stale += 1
            return   # a late copy of an older report
        rec.seq[domain] = seq
        prior = rec.view.get(domain)
        if "from" in entry and prior is not None:
            self._converted(rec, domain, entry)
        rec.view[domain] = entry
        sent = rec.pending.get(domain)
        if sent is not None:
            # Still on its way: the state it was made for, in its schema. A
            # domain converted to another schema since can't take it.
            counts = [entry["n"], entry["e"]] == sent["expect"]
            waiting = counts and entry["schema"] == sent["msg"]["schema"]
            if entry["n"] == sent["n"]:
                del rec.pending[domain]                      # applied
            elif waiting and not full:
                return                                       # not yet: still on its way
            else:
                # Lost, refused for a state the cloud saw too late, or the
                # schema moved: decided again from this state. Over local
                # edits, the change met a technician's: a conflict.
                del rec.pending[domain]
                if not counts and entry["e"] > 0:
                    rec.status[domain] = CONFLICT
                    return
        if rec.status.get(domain) == CONFLICT:
            return   # until the agent resolves it
        self._classify(rec, domain)

    def _converted(self, rec: Record, domain: str, entry: dict) -> None:
        """The device converted a domain in a firmware update: the cloud
        makes the same conversion of what it has (the draft, 2.7)."""
        old, new = entry["from"]["schema"], entry["schema"]
        before = self.content(domain, old, entry["from"]["content"])
        if before is not None:
            after = convert(domain, before, old, new)
            self.store(after, domain, new, self.was_delivered(domain, old, entry["from"]["content"]))
        if domain in rec.desired and rec.desired[domain][0] == old:
            after = convert(domain, rec.desired[domain][1], old, new)
            self.store(after, domain, new)
            rec.desired[domain] = (new, after)

    def _base_in_schema(self, domain: str, base: list, schema: int) -> bytes | None:
        """The base's hash in the content's schema, converting it if the
        device couldn't; None if the cloud never delivered the base."""
        bschema, bkey = base
        content = self.content(domain, bschema, bkey)
        if content is None or not self.was_delivered(domain, bschema, bkey):
            return None
        if bschema != schema:
            content = convert(domain, content, bschema, schema)
            self.store(content, domain, schema)
        return h(content)

    def _classify(self, rec: Record, domain: str) -> None:
        entry = rec.view[domain]
        if domain in rec.pending:
            return
        if self.content(domain, entry["schema"], entry["content"]) is None:
            rec.status[domain] = FETCHING
            self._send(rec.serial, {"t": "fetch", "domain": domain, "hash": entry["content"]})
            return
        base = self._base_in_schema(domain, entry["base"], entry["schema"])
        if base is None:
            rec.status[domain] = UNKNOWN_BASE
        elif entry["e"] > 0:
            rec.status[domain] = DRIFTED     # local edits, even back at the base's bytes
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

    def _change(self, rec: Record, domain: str, content: bytes, rebase: bool = False) -> None:
        """A change, or with rebase, the device's own content adopted: its
        hash in place of its bytes, which the device has."""
        change = next(self._ids)
        entry = rec.view[domain]
        rec.n[domain] = max(rec.n.get(domain, 0), entry["n"]) + 1
        expect = [entry["n"], entry["e"]]
        body = {"rebase": h(content)} if rebase else {"content": content}
        msg = {"t": "change", "id": change, "domain": domain, "schema": entry["schema"],
               "n": rec.n[domain], "expect": expect, **body}
        rec.pending[domain] = {"id": change, "n": rec.n[domain], "expect": expect, "content": h(content),
                               "msg": msg}
        rec.status[domain] = PENDING
        self.delivered.add((domain, entry["schema"], h(content)))
        self._send(rec.serial, msg)

    def resend(self, serial: str) -> bool:
        """The resend timer, for a connected device: a change not yet
        answered by a report, as it was sent, and a fetch not yet answered.
        Both go at QoS 0; the device's next report is their answer."""
        rec = self.devices[serial]
        sent = False
        for domain, pending in rec.pending.items():
            self._send(serial, pending["msg"])
            sent = True
        for domain, status in rec.status.items():
            if status == FETCHING:
                self._send(serial, {"t": "fetch", "domain": domain, "hash": rec.view[domain]["content"]})
                sent = True
        return sent

    def _send(self, serial: str, msg: dict) -> None:
        self.out.append((serial, msg))

    # --- The agent's decisions (the draft, 2.6) ------------------------------------

    def resolve(self, serial: str, domain: str, how: str, value: dict | None = None, by: str = "agent") -> None:
        """adopt: the device's content becomes the managed version.
        revert: the local edits are discarded, and the device gets what the
        cloud wants now: its desired version, the base only if nothing was
        desired since (phase 3). replace: a new version."""
        rec = self.devices[serial]
        entry = rec.view[domain]
        schema = entry["schema"]
        local = self.content(domain, schema, entry["content"])
        if how == "adopt":
            if local is None:
                raise ValueError("adopt needs the device's content")
            content = local
        elif how == "revert" and rec.desired.get(domain, (None,))[0] == schema:
            content = rec.desired[domain][1]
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
        self._change(rec, domain, content, rebase=how == "adopt")

    # --- Views for the tests -----------------------------------------------------

    def needing_agent(self) -> list[tuple[str, str, str]]:
        return [(r.serial, d, s) for r in self.devices.values() for d, s in r.status.items() if s in NEEDS_AGENT]
