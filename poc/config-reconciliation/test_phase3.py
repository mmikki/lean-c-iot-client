"""Phase 3: a small fleet through the same life as fleet.py's."""

import dcbor
import recon
from fleet import Fleet, calibration, split


def test_a_fleet_through_its_life_converges_with_one_version_of_each_shared_domain():
    fleet = Fleet(200, seed=3)
    fleet()                                   # checks the invariants at the end
    distinct = dict(fleet.grouping())
    assert {d: distinct[d] for d in ("telemetry", "fwd", "mqtt", "debug")} == dict.fromkeys(
        ("telemetry", "fwd", "mqtt", "debug"), 1)   # reverted devices got the fleet's change too
    assert distinct["cal0"] == 200


def test_a_large_calibration_is_split_to_fit_the_domain_limit():
    import random
    domains = split(calibration(random.Random(1)))
    assert len(domains) == 2
    assert all(len(dcbor.encode(v)) <= recon.MAX_DOMAIN_BYTES for v in domains.values())
    assert sum(len(v["channels"]) for v in domains.values()) == 64
