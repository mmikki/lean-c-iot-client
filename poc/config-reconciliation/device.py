"""The device: its storage, its reports, local edits with a licence, and
changes from the cloud, each for the state it expects: the two writers'
counters, n and e."""

from __future__ import annotations

import copy

import dcbor
from recon import EMPTY, MAX_DOMAIN_BYTES, MAX_DOMAINS, SCHEMAS, convert, h, verify_licence


class Device:
    def __init__(self, serial: str, firmware: dict[str, int], licensing_public, audit_capacity: int = 32):
        self.serial = serial
        self.firmware = dict(firmware)       # domain -> schema version
        self.licensing_public = licensing_public
        self.audit_capacity = audit_capacity
        self.online = False
        self.out: list[dict] = []
        # Reports the cloud hasn't acknowledged, by number: in RAM only, as
        # a restart's full report replaces them. Resent as they are, at QoS 0.
        self.unacked: dict[int, dict] = {}
        # What survives a restart (the draft, 2.3): each domain's schema,
        # content and base, the audit queue and its counters.
        self.flash = {"domains": {}, "audit": [], "next_seq": 1, "lost": 0, "edits": 0, "report_seq": 0,
                      "trusted_time": 0, "overwrote": []}

    # --- Manufacture -----------------------------------------------------

    def manufacture(self, profile: dict[str, bytes] | None) -> None:
        """The factory writes a profile, or some of it, or nothing: a domain
        left out is the empty domain (the draft, 2.4)."""
        profile = profile or {}
        assert len(self.firmware) <= MAX_DOMAINS
        for domain, version in self.firmware.items():
            content = profile.get(domain, EMPTY)
            self._check(domain, version, content)
            self.flash["domains"][domain] = {"schema": version, "content": content,
                                             "base": [version, h(content)]}

    # --- Reports -----------------------------------------------------------

    def entry(self, domain: str) -> dict:
        d = self.flash["domains"][domain]
        # n: the last change from the cloud applied; e: local edits since.
        e = {"schema": d["schema"], "content": h(d["content"]), "base": list(d["base"]),
             "n": d.get("n", 0), "e": d.get("e", 0)}
        if "from" in d:
            e["from"] = d["from"]
        return e

    def connect(self) -> None:
        self.online = True
        self._send({"t": "state", "full": True, "seq": self._next_report(),
                    "domains": {d: self.entry(d) for d in self.flash["domains"]}})
        self._send_audit()

    def disconnect(self) -> None:
        self.online = False

    def restart(self) -> None:
        self.online = False
        self.out.clear()
        self.unacked.clear()

    def _report(self, domain: str, **extra) -> None:
        if self.online:
            self._send({"t": "state", "seq": self._next_report(), "domains": {domain: self.entry(domain)}, **extra})

    def resend(self) -> bool:
        """The resend timer: every report not yet acknowledged, as it was
        sent, and the audit events. The cloud acknowledges a report only
        once it has stored it (the simple model's registration, 3)."""
        if not self.online:
            return False
        for msg in self.unacked.values():
            self.out.append(msg)
        if self.flash["audit"]:
            # Events not yet acknowledged; the count of lost ones rides with
            # them, and grows only when an event is added.
            self._send_audit()
        return bool(self.out)

    def _next_report(self) -> int:
        """Each report's number, kept in storage, so the cloud can tell a
        late copy of an old report from a new one."""
        self.flash["report_seq"] += 1
        return self.flash["report_seq"]

    def _send(self, msg: dict) -> None:
        if msg["t"] == "state":
            # A newer report of the same domains replaces an older one: only
            # the latest state matters (the draft, 2.3).
            for seq, old in list(self.unacked.items()):
                if msg.get("full") or (not old.get("full") and old["domains"].keys() <= msg["domains"].keys()):
                    del self.unacked[seq]
            self.unacked[msg["seq"]] = msg
        self.out.append(msg)

    def _send_audit(self) -> None:
        if self.online and (self.flash["audit"] or self.flash["lost"]):
            self._send({"t": "audit", "events": copy.deepcopy(self.flash["audit"]), "lost": self.flash["lost"]})

    # --- From the cloud ------------------------------------------------------

    def receive(self, msg: dict) -> None:
        kind = msg["t"]
        if kind == "fetch":
            d = self.flash["domains"].get(msg["domain"])
            if d is not None and h(d["content"]) == msg["hash"]:
                self._send({"t": "content", "domain": msg["domain"], "schema": d["schema"], "content": d["content"]})
            elif d is not None:
                # The cloud's view is old: a newer report of this domain was
                # lost. Its current state answers, numbered and acknowledged.
                self._report(msg["domain"])
        elif kind == "change":
            self._change(msg)
        elif kind == "state_ack":
            self.unacked.pop(msg["seq"], None)
        elif kind == "audit_ack":
            self.flash["audit"] = [e for e in self.flash["audit"] if e["seq"] > msg["seq"]]
        else:
            raise ValueError(kind)

    def _change(self, msg: dict) -> None:
        domain = msg["domain"]
        d = self.flash["domains"].get(domain)
        if d is not None and d.get("n", 0) == msg["n"]:
            self._report(domain, change=msg["id"], result="applied")   # a resent copy: answered again
            return
        if d is None or msg["schema"] != d["schema"]:
            self._report(domain, change=msg["id"], result="schema") if d else None
            return
        if "rebase" in msg:
            # Adopting the device's own content: only its hash comes, and
            # it must be what the device has (the draft, 2.6).
            if msg["rebase"] != h(d["content"]):
                self._report(domain, change=msg["id"], result="refused")
                return
            new = d["content"]
        else:
            new = msg["content"]
            try:
                self._check(domain, d["schema"], new)
            except ValueError:
                self._report(domain, change=msg["id"], result="invalid")
                return
        # The state the change was made for, by the two writers' counts: a
        # content can come back to earlier bytes (ABA), a count can't.
        if [d.get("n", 0), d.get("e", 0)] != msg["expect"]:
            self._report(domain, change=msg["id"], result="refused")   # the device never decides (2.5)
            return
        if d.get("e", 0) > 0 and "rebase" not in msg:
            # Local edits overwritten: allowed only by an agent's decision,
            # which the invariants look for.
            self.flash["overwrote"].append((domain, h(d["content"])))
        d["content"] = new
        d["base"] = [d["schema"], h(new)]
        d["n"] = msg["n"]   # the newest change applied, kept with the base
        d["e"] = 0
        d.pop("from", None)
        self._report(domain, change=msg["id"], result="applied")

    # --- Local edits (the draft, 2.8) ------------------------------------------

    def local_edit(self, domain: str, content: bytes, licence: bytes, now: int) -> str:
        if now < self.flash["trusted_time"]:
            return "clock"   # the clock went back past the last time trusted
        d = self.flash["domains"].get(domain)
        if d is None:
            return "domain"
        body, why = verify_licence(self.licensing_public, licence, self.serial, domain, now)
        if body is None:
            return why
        try:
            self._check(domain, d["schema"], content)
        except ValueError:
            return "invalid"
        self.flash["trusted_time"] = now
        before = h(d["content"])
        if d["base"] == [d["schema"], h(content)]:
            self.flash["back_to_base"] = self.flash.get("back_to_base", 0) + 1
        d["content"] = content
        d["e"] = d.get("e", 0) + 1   # drift, even if back at the base's bytes
        d.pop("from", None)
        self.flash["edits"] += 1
        event = {"seq": self.flash["next_seq"], "domain": domain, "schema": d["schema"], "before": before,
                 "after": h(content), "at": now, "licence": body["id"]}
        self.flash["next_seq"] += 1
        if len(self.flash["audit"]) >= self.audit_capacity:
            self.flash["audit"].pop(0)
            self.flash["lost"] += 1
        self.flash["audit"].append(event)
        self._report(domain)
        self._send_audit()
        return "ok"

    # --- Firmware updates (the draft, 2.7) ----------------------------------------

    def firmware_update(self, firmware: dict[str, int]) -> None:
        for domain, new in firmware.items():
            d = self.flash["domains"].get(domain)
            if d is None:
                self.flash["domains"][domain] = {"schema": new, "content": EMPTY, "base": [new, h(EMPTY)]}
                continue
            old = d["schema"]
            if new == old:
                continue
            in_sync = d["base"] == [old, h(d["content"])]
            prior = {"schema": old, "content": h(d["content"])}
            d["content"] = convert(domain, d["content"], old, new)
            d["schema"] = new
            d["from"] = prior
            if in_sync:
                d["base"] = [new, h(d["content"])]
            # else: the base stays in its old schema; the cloud converts it.
        self.firmware = dict(firmware)

    # --- Helpers ------------------------------------------------------------------

    @staticmethod
    def _check(domain: str, version: int, content: bytes) -> None:
        if len(content) > MAX_DOMAIN_BYTES:
            raise ValueError("larger than a domain may be")
        value = dcbor.decode(content)   # raises NotDeterministic, a ValueError
        if not SCHEMAS[(domain, version)].valid(value):
            raise ValueError("not valid in its schema")
