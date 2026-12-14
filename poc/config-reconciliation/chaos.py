"""Phase 2's randomised runs: a few devices, random operations under the
transport's faults, then a healing phase without faults where every
device comes back and the agent resolves everything; then the invariants.

    python3 poc/config-reconciliation/chaos.py --runs 500
"""

from __future__ import annotations

import argparse
import os
import sys
from collections import Counter

sys.path.insert(0, os.path.dirname(__file__))

import dcbor   # noqa: E402
from cloud import UNKNOWN_BASE   # noqa: E402
from recon import NO_EDITS, Limits   # noqa: E402
from sim import Faults, World   # noqa: E402

FAULTS = Faults(duplicate=0.1, loss=0.1, db_failure=0.05)

# The integrator's choices, mixed in a run (the draft, 2.11): the gateway's
# defaults, a device without local edits, one without an audit queue, and
# one with a long queue sent in small batches.
LIMITS = [Limits(), NO_EDITS, Limits(audit_events=0), Limits(audit_events=200, domain_bytes=512, max_packet=1024)]


def value(rng, domain: str, schema: int) -> dict:
    if domain == "telemetry":
        v = {"enabled": rng.random() < 0.8}
        if schema < 3:
            v["interval_s"] = rng.choice([1, 5, 10, 60])
        else:
            v["interval_ms"] = rng.choice([500, 1000, 5000])
        if schema >= 2 and rng.random() < 0.5:
            v["batch"] = rng.choice([1, 4])
        return v
    if domain == "fwd":
        return {"rules": [{"name": "r", "dir": "up", "from": "cloud/out/#", "to": "x/", "qos": rng.choice([0, 1])}]}
    if domain == "mqtt":
        return {"keep_alive_s": rng.choice([30, 60]), "backoff_min_ms": 1000, "backoff_max_ms": 60000,
                "refused_delay_s": 600}
    return {"level": rng.randint(0, 4)}


class Run:
    def __init__(self, seed: int, devices: int = 4, steps: int = 300, faults: Faults = FAULTS):
        self.world = World(faults=faults, seed=seed)
        self.rng = self.world.rng
        self.steps = steps
        self.stats: Counter = Counter()
        for i in range(devices):
            self.world.manufacture(f"SN-{i}", write=self.rng.random() < 0.7, limits=self.rng.choice(LIMITS))
        self.serials = list(self.world.devices)

    # --- Operations ----------------------------------------------------------------

    def op(self) -> None:
        w, rng = self.world, self.rng
        serial = rng.choice(self.serials)
        dev = w.devices[serial]
        r = rng.random()
        w.now += rng.randint(1, 120)
        if r < 0.15:
            if not dev.online:
                dev.connect()
        elif r < 0.22:
            w.disconnect(serial)
        elif r < 0.25:
            w.restart(serial)
        elif r < 0.37:
            domain = rng.choice(list(dev.flash["domains"]))
            schema = dev.flash["domains"][domain]["schema"]
            got = dev.local_edit(domain, dcbor.encode(value(rng, domain, schema)),
                                 w.licence(serial, [domain], licence_id=f"lic-{w.now}"), w.now)
            self.stats["edit." + got] += 1
        elif r < 0.50:
            rec = w.cloud.devices[serial]
            if rec.view:
                domain = rng.choice(list(rec.view))
                w.cloud.desire(serial, domain, rec.view[domain]["schema"],
                               value(rng, domain, rec.view[domain]["schema"]))
                self.stats["desire"] += 1
        elif r < 0.53:
            version = dev.firmware["telemetry"]
            if version < 3:   # an update restarts the device
                w.restart(serial)
                dev.firmware_update({**dev.firmware, "telemetry": version + 1})
                self.stats["firmware"] += 1
        elif r < 0.65:
            self.agent(one=True)
        else:
            for _ in range(rng.randint(1, 8)):
                if not w.step():
                    break

    def agent(self, one: bool = False) -> int:
        """The agent: an automatic one, with random decisions among those
        possible."""
        w, rng = self.world, self.rng
        todo = w.needing_agent()
        rng.shuffle(todo)
        done = 0
        for serial, domain, status in todo[:1] if one else todo:
            self.stats["agent." + status] += 1
            hows = ["adopt", "replace"] + (["revert"] if status != UNKNOWN_BASE else [])
            how = rng.choice(hows)
            schema = w.cloud.devices[serial].view[domain]["schema"]
            try:
                w.cloud.resolve(serial, domain, how, value(rng, domain, schema) if how == "replace" else None)
                done += 1
            except ValueError:
                self.stats["agent.cant_" + how] += 1
        return done

    # --- A run -----------------------------------------------------------------------

    def chaos(self) -> None:
        for _ in range(self.steps):
            self.op()
            self.world.check(settled=False, audit=False)

    def heal(self, rounds: int = 50) -> None:
        """No more faults: every device comes back, and the agent resolves
        until nothing waits for it."""
        w = self.world
        w.faults = Faults()
        for dev in w.devices.values():
            if not dev.online:
                dev.connect()
        w.run()
        for _ in range(rounds):
            if not w.needing_agent():
                return
            self.agent()
            w.run()
        raise AssertionError(f"the agent never finished: {w.needing_agent()}")

    def __call__(self) -> Counter:
        self.chaos()
        self.heal()
        self.world.check()
        w = self.world
        self.stats["reports.stale_ignored"] += w.cloud.stale
        self.stats["reports"] += len(w.sizes["up.state"])
        self.stats["records.contradicted"] += sum(len(r.contradicted) for r in w.cloud.devices.values())
        for serial, dev in w.devices.items():
            self.stats["overwrote.decided"] += len(dev.flash["overwrote"])
        return self.stats


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("--runs", type=int, default=200)
    p.add_argument("--first", type=int, default=1)
    args = p.parse_args()
    totals, failed = Counter(), []
    for seed in range(args.first, args.first + args.runs):
        try:
            totals += Run(seed)()
        except AssertionError as e:
            failed.append((seed, repr(e)[:160]))
    print(f"{args.runs - len(failed)} of {args.runs} runs passed")
    for seed, why in failed[:15]:
        print(f"  seed {seed}: {why}")
    for k, v in sorted(totals.items()):
        print(f"  {k:<28}{v:>8}")


if __name__ == "__main__":
    main()
