"""An imagined wind farm, to show what contents by hash are for in a large
industrial system (the draft, open question 1). Every domain here is
invented for the example, not taken from a real turbine.

Three sites in two countries: turbines of two models, each with its own
calibrations, and a met mast per site, a small sensor without local
edits (the draft, 2.11). Through its life: commissioning by the cloud, a
blade recalibrated on site, a grid code changed in one country, a site's
bat curtailment for the season, a vibration sensor replaced, a mast's
anemometer recalibrated from the cloud.

    python3 poc/config-reconciliation/windfarm.py --scale 1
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
from cloud import DRIFTED   # noqa: E402
from recon import NO_EDITS, Limits, Rows, schema   # noqa: E402
from sim import World   # noqa: E402

# --- The integrator's choices (2.11) --------------------------------------------------

# A turbine's controller: Linux, storage to spare, technicians on site.
TURBINE = Limits(domains=64, domain_bytes=4096, audit_events=500, max_packet=16384)
# A met mast's sensor node: a microcontroller, configured only by the cloud.
MAST = Limits(domains=4, domain_bytes=256, local_edits=False, audit_events=0, max_packet=512)

CMS_DOMAINS = [f"cms{i}" for i in range(8)]
BLADES = ["pitch0", "pitch1", "pitch2"]

# Reason codes: the product's own, passed through by the device.
COMMISSIONING, REPAIR, RECALIBRATION, TROUBLESHOOTING = 1, 2, 3, 4

# --- The schemas: positional tables for the large domains (2.2) ---------------------------

schema("grid", 1, {"code": (int, True),
                   "params": (Rows(2), True),     # [parameter, value]
                   "q_of_u": (Rows(2), True),     # reactive power against voltage: [mV, mvar]
                   "frt": (Rows(2), True),        # fault ride-through: [ms, voltage in ‰]
                   "f_response": (Rows(2), True)})   # [mHz, power in ‰]
schema("power", 1, {"rated_kw": (int, True), "cut_in_cms": (int, True), "cut_out_cms": (int, True),
                    "curve": (Rows(3), True)})    # [wind in cm/s, kW, thrust coefficient in ‰]
schema("curtail", 1, {"windows": (Rows(6), True)})   # [kind, from month, to month, from hour, to hour, kW]
for _b in BLADES:
    schema(_b, 1, {"zero_mdeg": (int, True), "gain": (int, True), "encoder": (int, True)})
for _c in CMS_DOMAINS:
    schema(_c, 1, {"rows": (Rows(6), True)})   # [sensor, band, offset, gain, alarm, trip]
schema("yaw", 1, {"misalign_mdeg": (int, True), "speed_mdeg_s": (int, True), "untwist_turns": (int, True)})
schema("icing", 1, {"detect": (bool, True), "stop_below_mC": (int, True), "heater": (bool, True)})
schema("scada", 1, {"interval_s": (int, True), "points": (Rows(2), True)})   # [point, deadband]
schema("anemo", 1, {"slope": (int, True), "offset": (int, True)})
schema("mast", 1, {"interval_s": (int, True), "average_s": (int, True)})

MODELS = {   # product -> rated kW
    "turbine-a": 4200,
    "turbine-b": 6000,
}
SITES = [   # (site, country, model, turbines)
    ("north", 1, "turbine-a", 120),
    ("ridge", 1, "turbine-b", 80),
    ("coast", 2, "turbine-a", 100),
]
NOISE, FLICKER, BATS = 1, 2, 3


# --- The contents -------------------------------------------------------------------------

def grid_code(country: int, revision: int = 0) -> dict:
    """A country's grid code settings, the same for every turbine there."""
    r = country * 1000 + revision
    return {"code": country,
            "params": [[p, (p * 7919 + r) % 50000] for p in range(1, 121)],
            "q_of_u": [[900 + 10 * i, (i - 10) * 150 + revision] for i in range(21)],
            "frt": [[0, 0], [150, 0], [500, 300 + country * 50], [1500, 850], [3000, 900]],
            "f_response": [[49800 + 50 * i, 1000 - 40 * i * country] for i in range(10)]}


def power_curve(rated_kw: int) -> dict:
    """The power curve of one model, from 3 m/s to 25 m/s."""
    curve = []
    for i in range(45):
        ws = 300 + 50 * i
        kw = min(rated_kw, int(rated_kw * ((ws - 300) / 900) ** 3)) if ws < 1200 else rated_kw
        curve.append([ws, kw, max(100, 800 - 15 * i)])
    return {"rated_kw": rated_kw, "cut_in_cms": 300, "cut_out_cms": 2500, "curve": curve}


def curtailment(site: str, season: int = 0, noise: bool = False) -> dict:
    windows = [[FLICKER, 3, 9, 6, 9, 0]]
    if site == "ridge":
        windows.append([BATS, 5 + season, 9, 20, 4, 0])   # bats from May, or later in another season
    if noise:
        windows.append([NOISE, 1, 12, 22, 6, 2500])         # near houses: quieter at night
    return {"windows": windows}


def pitch(rng) -> dict:
    return {"zero_mdeg": rng.randint(-500, 500), "gain": rng.randint(9800, 10200), "encoder": rng.randint(0, 4095)}


def cms(rng) -> list[list[int]]:
    """The condition monitoring's vibration sensors, unique to each
    turbine: 96 sensors, 12 frequency bands each."""
    return [[s, b, rng.randint(-2000, 2000), rng.randint(9000, 11000), rng.randint(1000, 5000),
             rng.randint(5000, 20000)] for s in range(96) for b in range(12)]


def split(rows: list, limit: int) -> dict[str, dict]:
    """Rows into as many CMS domains as the domain limit asks."""
    domains, part, size = {}, [], 0
    overhead = len(dcbor.encode({"rows": []})) + 4   # the array's head can grow to 5 bytes
    for r in rows:
        row = len(dcbor.encode(r))
        if part and overhead + size + row > limit:
            domains[CMS_DOMAINS[len(domains)]] = {"rows": part}
            part, size = [], 0
        part.append(r)
        size += row
    domains[CMS_DOMAINS[len(domains)]] = {"rows": part}
    assert all(len(dcbor.encode(v)) <= limit for v in domains.values())
    return domains


PROFILE = {   # per model: written at manufacture
    "yaw": {"misalign_mdeg": 8000, "speed_mdeg_s": 500, "untwist_turns": 3},
    "icing": {"detect": True, "stop_below_mC": -2000, "heater": True},
    "scada": {"interval_s": 1, "points": [[p, 5] for p in range(40)]},
}


# --- The farm -------------------------------------------------------------------------------

class Farm:
    def __init__(self, scale: float = 1.0, seed: int = 1):
        self.world = World(seed=seed, limits=TURBINE)
        self.rng = self.world.rng
        self.turbines: dict[str, tuple[str, int, str]] = {}   # serial -> (site, country, model)
        self.masts: dict[str, str] = {}                        # serial -> site
        for site, country, model, count in SITES:
            for i in range(max(1, round(count * scale))):
                self.turbines[f"{site[0].upper()}T-{i:03d}"] = (site, country, model)
            self.masts[f"{site[0].upper()}M-0"] = site
        self.near_houses = {s for s, (site, _, _) in self.turbines.items() if site == "coast"
                            and int(s[-3:]) < max(1, round(10 * scale))}
        self.report: list[tuple[str, dict]] = []
        self.agent_work: Counter = Counter()
        for model, rated in MODELS.items():
            self.world.cloud.add_profile(model, "default", {
                "power": (1, power_curve(rated)), **{d: (1, v) for d, v in PROFILE.items()}})
        self.world.cloud.add_profile("mast", "default", {"mast": (1, {"interval_s": 600, "average_s": 600})})

    def phase(self, name: str, action) -> None:
        w = self.world
        before = {k: (len(v), sum(v)) for k, v in w.sizes.items()}
        started = time.monotonic()
        action()
        w.run()
        after = {k: (len(v), sum(v)) for k, v in w.sizes.items()}
        delta = {k: (after[k][0] - before.get(k, (0, 0))[0], after[k][1] - before.get(k, (0, 0))[1])
                 for k in after if after[k] != before.get(k)}
        self.report.append((name, {"messages": delta, "seconds": time.monotonic() - started,
                                   "agent": len(w.needing_agent())}))

    # --- Its life ------------------------------------------------------------------------------

    def manufacture(self) -> None:
        """The factory writes each model's profile and each turbine's own
        calibrations; the grid code and the curtailment it leaves empty,
        for the cloud to commission."""
        w = self.world
        for serial, (_, _, model) in self.turbines.items():
            own = {**{b: pitch(self.rng) for b in BLADES}, **split(cms(self.rng), TURBINE.domain_bytes)}
            firmware = {d: 1 for d in ("grid", "power", "curtail", *PROFILE, *own)}
            w.manufacture(serial, firmware=firmware, own=own, limits=TURBINE, product=model)
        for serial in self.masts:
            own = {"anemo": {"slope": self.rng.randint(9900, 10100), "offset": self.rng.randint(-50, 50)}}
            w.manufacture(serial, firmware={"mast": 1, "anemo": 1}, own=own, limits=MAST, product="mast")

    def connect_all(self) -> None:
        for serial in self.world.devices:
            self.world.devices[serial].connect()

    def commission(self) -> None:
        """The cloud writes each country's grid code and each site's
        curtailment; turbines near houses get a noise window too."""
        w = self.world
        for serial, (site, country, _) in self.turbines.items():
            w.cloud.desire(serial, "grid", 1, grid_code(country))
            w.cloud.desire(serial, "curtail", 1, curtailment(site, noise=serial in self.near_houses))

    def recalibrate_blades(self) -> None:
        """A technician recalibrates one blade on 3 % of the turbines."""
        w = self.world
        self.recalibrated = [s for s in self.turbines if self.rng.random() < 0.03]
        for serial in self.recalibrated:
            blade = self.rng.choice(BLADES)
            assert w.devices[serial].local_edit(blade, dcbor.encode(pitch(self.rng)),
                                                w.licence(serial, [blade]), w.now, RECALIBRATION) == "ok"

    def grid_code_change(self) -> None:
        """Country 1 revises its grid code: every turbine there."""
        w = self.world
        for serial, (_, country, _) in self.turbines.items():
            if country == 1:
                w.cloud.desire(serial, "grid", 1, grid_code(1, revision=1))

    def bat_season(self) -> None:
        """The bats come later this year at the ridge."""
        w = self.world
        for serial, (site, _, _) in self.turbines.items():
            if site == "ridge":
                w.cloud.desire(serial, "curtail", 1, curtailment(site, season=1))

    def replace_sensor(self) -> None:
        """A vibration sensor replaced on 2 % of the turbines: its rows in
        one CMS domain, written by the technician's tool."""
        w = self.world
        for serial in (s for s in self.turbines if self.rng.random() < 0.02):
            dev = w.devices[serial]
            domain = self.rng.choice([d for d in CMS_DOMAINS if d in dev.flash["domains"]])
            rows = dcbor.decode(dev.flash["domains"][domain]["content"])["rows"]
            sensor = rows[0][0]
            rows = [[s, b, self.rng.randint(-2000, 2000), self.rng.randint(9000, 11000), a, t]
                    if s == sensor else [s, b, o, g, a, t] for s, b, o, g, a, t in rows]
            assert dev.local_edit(domain, dcbor.encode({"rows": rows}), w.licence(serial, [domain]),
                                  w.now, REPAIR) == "ok"

    def recalibrate_masts(self) -> None:
        """A mast's anemometer, recalibrated from the cloud, after a
        comparison with a reference: the mast takes no local edits."""
        w = self.world
        for serial in self.masts:
            w.cloud.desire(serial, "anemo", 1, {"slope": self.rng.randint(9900, 10100),
                                                "offset": self.rng.randint(-50, 50)})

    def agent(self) -> None:
        """By rules: a technician's calibration or repair is adopted, with a
        rebase; other drift is reverted."""
        w = self.world
        for _ in range(5):
            todo = w.needing_agent()
            if not todo:
                return
            for serial, domain, status in todo:
                calibration = domain in BLADES or domain in CMS_DOMAINS
                how = "adopt" if calibration and status == DRIFTED else "revert" if status == DRIFTED else "replace"
                value = dcbor.decode(w.cloud.devices[serial].desired[domain][1]) if how == "replace" else None
                w.cloud.resolve(serial, domain, how, value)
                self.agent_work[f"{status}.{how}"] += 1
            w.run()

    def __call__(self) -> None:
        self.phase("manufacture", self.manufacture)
        self.phase("first connection", self.connect_all)
        self.phase("commissioning", self.commission)
        self.phase("a blade recalibrated on site", self.recalibrate_blades)
        self.phase("the agent", self.agent)
        self.phase("a grid code revised", self.grid_code_change)
        self.phase("the bat season", self.bat_season)
        self.phase("a vibration sensor replaced", self.replace_sensor)
        self.phase("the agent", self.agent)
        self.phase("the masts recalibrated", self.recalibrate_masts)
        self.world.check()

    # --- The figures --------------------------------------------------------------------------

    def grouping(self) -> list[tuple[str, int]]:
        seen: dict[str, set] = {}
        for rec in self.world.cloud.devices.values():
            for domain, entry in rec.view.items():
                seen.setdefault(domain, set()).add((entry["schema"], entry["content"]))
        return sorted((d, len(v)) for d, v in seen.items())

    def storage(self, serial: str) -> dict[str, int]:
        dev = self.world.devices[serial]
        domains = dev.flash["domains"]
        return {"contents": sum(len(d["content"]) for d in domains.values()),
                "per-domain records": (1 + 4 + 2) * len(domains),
                "audit queue": dev.limits.audit_events * 130}


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("--scale", type=float, default=1.0, help="the number of turbines, against 300")
    p.add_argument("--seed", type=int, default=1)
    args = p.parse_args()
    farm = Farm(args.scale, args.seed)
    farm()
    w = farm.world
    print(f"{len(farm.turbines)} turbines and {len(farm.masts)} met masts, seed {args.seed}: "
          f"the invariants hold\n")
    for name, r in farm.report:
        msgs = r["messages"]
        total = sum(c for c, _ in msgs.values())
        size = sum(b for _, b in msgs.values())
        print(f"{name}: {total} messages, {size / 1024:.0f} KiB; {r['agent']} waiting for the agent")
        for k, (c, b) in sorted(msgs.items()):
            print(f"    {k:<18}{c:>7}{b / max(c, 1):>8.0f} B each")
    print("\nthe agent's work:", dict(farm.agent_work))
    print("\ndistinct contents per domain:", ", ".join(f"{d} {c}" for d, c in farm.grouping()))
    store = w.cloud.contents
    total = sum(len(dev.flash["domains"][d]["content"]) for dev in w.devices.values() for d in dev.flash["domains"])
    print(f"the cloud's contents: {len(store)} ({sum(map(len, store.values())) / 1024:.0f} KiB), "
          f"against {total / 1024:.0f} KiB on the devices")
    for serial in (next(iter(farm.turbines)), next(iter(farm.masts))):
        dev = w.devices[serial]
        st = farm.storage(serial)
        full = dcbor.encode({"v": recon.V, "seq": recon.FIRST_REPORT, "full": True,
                             "domains": {d: dev.entry(d) for d in dev.flash["domains"]}})
        print(f"\n{serial}, {len(dev.flash['domains'])} domains: storage",
              ", ".join(f"{k} {v} B" for k, v in st.items()), f"= {sum(st.values())} B;",
              f"its full report {len(full)} B")
        for d in sorted(dev.flash["domains"]):
            print(f"    {d:<9}{len(dev.flash['domains'][d]['content']):>6} B")


if __name__ == "__main__":
    main()
