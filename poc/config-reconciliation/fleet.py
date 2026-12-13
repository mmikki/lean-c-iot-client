"""Phase 3: a fleet through its life, with each device's own calibration
over several domains; what it costs in messages, bytes and storage, and
how well the cloud can group devices by hash.

    python3 poc/config-reconciliation/fleet.py --devices 10000 --seed 1
"""

from __future__ import annotations

import argparse
import os
import sys
import time
from collections import Counter

sys.path.insert(0, os.path.dirname(__file__))

import dcbor   # noqa: E402
import recon   # noqa: E402
from cloud import CONFLICT, DRIFTED, UNKNOWN_BASE   # noqa: E402
from sim import FIRMWARE_1, World   # noqa: E402

CHANNELS = 64
AUDIT_EVENT_MAX = 130   # bytes, a stored event with 128-bit hashes (phase 1: 118 as a message)


# --- The calibration: unique to each device, over as many domains as it needs --------

def calibration(rng) -> list[dict]:
    return [{"ch": ch, "offset": rng.randint(-2000, 2000), "gain": rng.randint(9000, 11000),
             "tc": rng.randint(-200, 200)} for ch in range(CHANNELS)]


def split(channels: list[dict]) -> dict[str, dict]:
    """Channels into domains, as many per domain as fit its limit."""
    domains, part = {}, []
    for c in channels:
        if part and len(dcbor.encode({"channels": part + [c]})) > recon.MAX_DOMAIN_BYTES:
            domains[recon.CAL_DOMAINS[len(domains)]] = {"channels": part}
            part = []
        part.append(c)
    domains[recon.CAL_DOMAINS[len(domains)]] = {"channels": part}
    return domains


# --- The fleet --------------------------------------------------------------------------

class Fleet:
    def __init__(self, devices: int, seed: int):
        self.world = World(seed=seed, audit_capacity=32)
        self.rng = self.world.rng
        self.serials = [f"SN-{i:05d}" for i in range(devices)]
        self.report: list[tuple[str, dict]] = []
        self.agent_work: Counter = Counter()

    def phase(self, name: str, action) -> None:
        w = self.world
        before = {k: (len(v), sum(v)) for k, v in w.sizes.items()}
        started = time.monotonic()
        action()
        w.run()
        took = time.monotonic() - started
        after = {k: (len(v), sum(v)) for k, v in w.sizes.items()}
        delta = {k: (after[k][0] - before.get(k, (0, 0))[0], after[k][1] - before.get(k, (0, 0))[1])
                 for k in after if after[k] != before.get(k)}
        self.report.append((name, {"messages": delta, "seconds": took, "agent": len(w.needing_agent())}))

    def sample(self, fraction: float) -> list[str]:
        return [s for s in self.serials if self.rng.random() < fraction]

    # --- Its life ---------------------------------------------------------------------

    def manufacture(self) -> None:
        for serial in self.serials:
            own = split(calibration(self.rng))
            firmware = {**FIRMWARE_1, **{d: 1 for d in own}}
            self.world.manufacture(serial, write=self.rng.random() < 0.7, firmware=firmware, own=own)

    def connect_all(self) -> None:
        for serial in self.serials:
            self.world.devices[serial].connect()

    def fleet_change(self) -> None:
        """An operator's change to every device's telemetry: 10 % are
        offline, and 2 % have a technician's edit on it."""
        w = self.world
        self.offline = self.sample(0.10)
        for serial in self.sample(0.02):
            dev = w.devices[serial]
            schema = dev.flash["domains"]["telemetry"]["schema"]
            dev.local_edit("telemetry", dcbor.encode({"enabled": True, "interval_s": 5}),
                           w.licence(serial, ["telemetry"]), w.now)
        w.run()
        for serial in self.offline:
            w.devices[serial].disconnect()
        for serial in self.serials:
            w.cloud.desire(serial, "telemetry", w.cloud.devices[serial].view["telemetry"]["schema"],
                           {"enabled": True, "interval_s": 30})

    def offline_return(self) -> None:
        """The offline devices come back; a quarter of their sessions had
        expired, and their changes with them."""
        for serial in self.offline:
            if self.rng.random() < 0.25:
                self.world.down[serial].clear()
            self.world.devices[serial].connect()

    def firmware_update(self) -> None:
        """Telemetry's schema 1 to 3, incompatible, on every device: each
        restarts and reconnects."""
        w = self.world
        for serial in self.serials:
            dev = w.devices[serial]
            w.restart(serial)
            dev.firmware_update({**dev.firmware, "telemetry": 3})
            dev.connect()

    def recalibrate(self) -> None:
        """5 % of the devices are recalibrated on site: every calibration
        domain edited, with one licence for them all."""
        w = self.world
        for serial in self.sample(0.05):
            dev = w.devices[serial]
            own = split(calibration(self.rng))
            lic = w.licence(serial, list(own))
            for domain, value in own.items():
                assert dev.local_edit(domain, dcbor.encode(value), lic, w.now) == "ok"

    def agent(self) -> None:
        """An automatic agent, by rules: a technician's calibration is
        adopted; other drift is reverted; a conflict or an unknown base gets
        the desired version."""
        w = self.world
        for _ in range(5):
            todo = w.needing_agent()
            if not todo:
                return
            for serial, domain, status in todo:
                rec = w.cloud.devices[serial]
                if domain.startswith("cal"):
                    how, value = "adopt", None
                elif status == DRIFTED:
                    how, value = "revert", None
                else:
                    how, value = "replace", dcbor.decode(rec.desired[domain][1])
                try:
                    w.cloud.resolve(serial, domain, how, value)
                    self.agent_work[f"{status}.{how}"] += 1
                except ValueError:
                    self.agent_work[f"{status}.cant_{how}"] += 1
            w.run()

    def __call__(self) -> None:
        self.phase("manufacture", self.manufacture)
        self.phase("first connection", self.connect_all)
        self.phase("a change to the fleet", self.fleet_change)
        self.phase("the offline return", self.offline_return)
        self.phase("the agent", self.agent)
        self.phase("a firmware update (incompatible)", self.firmware_update)
        self.phase("recalibration on site", self.recalibrate)
        self.phase("the agent", self.agent)
        self.world.check()

    # --- The figures --------------------------------------------------------------------

    def grouping(self) -> list[tuple[str, int]]:
        """Distinct contents per domain across the fleet."""
        seen: dict[str, set] = {}
        for rec in self.world.cloud.devices.values():
            for domain, entry in rec.view.items():
                seen.setdefault(domain, set()).add((entry["schema"], entry["content"]))
        return sorted((d, len(v)) for d, v in seen.items())

    def storage(self, serial: str) -> dict[str, int]:
        dev = self.world.devices[serial]
        domains = dev.flash["domains"]
        meta = 1 + 1 + recon.HASH_LEN + 4 + 2   # schema, base schema and hash, n, e
        return {"contents": sum(len(d["content"]) for d in domains.values()),
                "per-domain records": meta * len(domains),
                "audit queue": dev.audit_capacity * AUDIT_EVENT_MAX,
                "counters": 4 * 5}


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("--devices", type=int, default=10_000)
    p.add_argument("--seed", type=int, default=1)
    args = p.parse_args()
    fleet = Fleet(args.devices, args.seed)
    fleet()
    n = args.devices
    print(f"{n} devices, seed {args.seed}: the invariants hold\n")
    for name, r in fleet.report:
        msgs = r["messages"]
        total = sum(c for c, _ in msgs.values())
        size = sum(b for _, b in msgs.values())
        print(f"{name}: {total} messages, {size / 1024:.0f} KiB, {total / n:.2f} per device, "
              f"{size / n:.0f} B per device; {r['agent']} waiting for the agent; {r['seconds']:.1f} s")
        for k, (c, b) in sorted(msgs.items()):
            print(f"    {k:<16}{c:>8}{b / max(c, 1):>8.0f} B each")
    print("\nthe agent's work:", dict(fleet.agent_work))
    print("\ndistinct contents per domain:", ", ".join(f"{d} {c}" for d, c in fleet.grouping()))
    store = fleet.world.cloud.contents
    total = sum(len(dev.flash["domains"][d]["content"]) for dev in fleet.world.devices.values()
                for d in dev.flash["domains"])
    print(f"the cloud's contents: {len(store)} ({sum(map(len, store.values())) / 1024:.0f} KiB), "
          f"against {total / 1024:.0f} KiB on the devices")
    one = fleet.serials[0]
    st = fleet.storage(one)
    print(f"\nstorage on a device with {len(fleet.world.devices[one].flash['domains'])} domains:",
          ", ".join(f"{k} {v} B" for k, v in st.items()), f"= {sum(st.values())} B")
    dev = fleet.world.devices[one]
    full = dcbor.encode({"t": "state", "seq": 1, "full": True, "domains": {d: dev.entry(d) for d in dev.flash["domains"]}})
    print(f"its full state report: {len(full)} B")
    cal = calibration(fleet.rng)
    keyed = len(dcbor.encode({"channels": cal}))
    positional = len(dcbor.encode({"channels": [[c["ch"], c["offset"], c["gain"], c["tc"]] for c in cal]}))
    print(f"a {CHANNELS}-channel calibration: {keyed} B with text keys, {len(split(cal))} domains; "
          f"{positional} B as arrays")


if __name__ == "__main__":
    main()
