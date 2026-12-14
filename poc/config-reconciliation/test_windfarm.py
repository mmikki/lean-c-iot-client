"""The wind farm at a tenth of its size: the same life as windfarm.py's."""

import dcbor
from recon import FIRST_REPORT
from windfarm import CMS_DOMAINS, MAST, TURBINE, Farm


def test_the_farm_converges_with_shared_contents_and_its_masts_never_drift():
    farm = Farm(scale=0.1, seed=2)
    farm()                                           # checks the invariants at the end
    w = farm.world
    distinct = dict(farm.grouping())
    assert distinct["grid"] == 2                    # one grid code per country, revised in one
    assert distinct["power"] == 2                   # one power curve per model
    assert distinct["curtail"] == 3                 # a site's season, and the turbines near houses
    assert distinct["yaw"] == distinct["icing"] == distinct["scada"] == 1
    assert distinct["pitch0"] == len(farm.turbines)  # each turbine's own
    for serial in farm.masts:
        rec = w.cloud.devices[serial]
        assert rec.limits["local_edits"] is False and not rec.audit
        assert all(w.devices[serial].flash["domains"][d]["e"] == 0 for d in ("anemo", "mast"))


def test_a_turbines_domains_and_reports_fit_its_limits():
    farm = Farm(scale=0.1, seed=2)
    farm()
    for serial in farm.turbines:
        dev = farm.world.devices[serial]
        assert len(dev.flash["domains"]) <= TURBINE.domains
        assert all(len(d["content"]) <= TURBINE.domain_bytes for d in dev.flash["domains"].values())
        assert sum(d in dev.flash["domains"] for d in CMS_DOMAINS) == 5
        full = dcbor.encode({"v": 1, "seq": FIRST_REPORT, "full": True,
                             "domains": {d: dev.entry(d) for d in dev.flash["domains"]}})
        assert len(full) <= TURBINE.max_packet
    for serial in farm.masts:
        dev = farm.world.devices[serial]
        assert all(len(d["content"]) <= MAST.domain_bytes for d in dev.flash["domains"].values())


def test_a_technicians_calibration_is_adopted_with_a_rebase_not_its_bytes():
    farm = Farm(scale=0.1, seed=2)
    farm()
    assert farm.agent_work and set(farm.agent_work) == {"drifted.adopt"}
    adopted = {(d["serial"], d["domain"]) for d in farm.world.cloud.decisions if d["how"] == "adopt"}
    for serial, domain in adopted:
        assert domain in CMS_DOMAINS or domain.startswith("pitch")
