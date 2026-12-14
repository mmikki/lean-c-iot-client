"""What the integrator chooses (the draft, 2.11): the limits, the audit
queue's length, whether local edits are allowed, the licence verifier and
the reason code; announced by the device and checked by the cloud."""

import dcbor
import pytest
from cloud import DRIFTED, OK, OVER_LIMIT
from recon import NO_EDITS, Limits
from sim import Faults, World


def world(limits: Limits, faults: Faults | None = None, seed: int | None = None) -> World:
    w = World(limits=limits, faults=faults, seed=seed)
    w.manufacture("SN-1")
    w.connect("SN-1")
    return w


# --- The announcement ---------------------------------------------------------------

def test_the_device_announces_its_limits_at_each_connection():
    w = world(Limits(domain_bytes=512, audit_events=8))
    assert w.cloud.devices["SN-1"].limits == {"domains": 16, "domain_bytes": 512, "local_edits": True,
                                              "audit_events": 8, "max_packet": 4096}
    assert "up.register" not in w.sizes               # the simple model's registration, not this protocol's


def test_the_cloud_refuses_a_change_larger_than_the_device_takes():
    w = world(Limits(domain_bytes=128))
    rules = [{"name": f"rule{i}", "dir": "up", "from": "cloud/out/#", "to": "x/", "qos": 1} for i in range(4)]
    with pytest.raises(ValueError, match="larger than"):
        w.desire("SN-1", "fwd", {"rules": rules})
    assert not w.sizes["down.change"]
    w.check()


def test_a_change_desired_before_the_limits_were_known_waits_for_the_agent():
    w = World(limits=Limits(domain_bytes=128))
    w.manufacture("SN-1")
    rules = [{"name": f"rule{i}", "dir": "up", "from": "cloud/out/#", "to": "x/", "qos": 1} for i in range(4)]
    w.cloud.devices["SN-1"].desired["fwd"] = (1, dcbor.encode({"rules": rules}))
    w.connect("SN-1")
    assert w.cloud.devices["SN-1"].status["fwd"] == OVER_LIMIT
    assert not w.sizes["down.change"]
    w.resolve("SN-1", "fwd", "replace", {"rules": rules[:1]})
    w.check()


def test_a_domain_must_fit_one_message():
    with pytest.raises(ValueError):
        Limits(domain_bytes=4096, max_packet=4096)


# --- A device without local edits ----------------------------------------------------

def test_a_device_without_local_edits_refuses_them_never_drifts_and_takes_changes():
    w = world(NO_EDITS)
    dev = w.devices["SN-1"]
    assert dev.verifier is None                       # no licence check on the device
    assert w.edit("SN-1", "debug", {"level": 5}) == "not allowed"
    assert dev.flash["domains"]["debug"]["e"] == 0
    w.desire("SN-1", "debug", {"level": 1})
    assert w.content_of("SN-1", "debug") == {"level": 1}
    assert not w.needing_agent()
    assert not w.sizes["up.audit"]
    w.check()


def test_a_device_without_local_edits_has_no_audit_queue():
    with pytest.raises(ValueError):
        Limits(local_edits=False, audit_events=8)


# --- A device without an audit queue ----------------------------------------------------

def test_without_an_audit_queue_an_edit_is_still_drift_but_has_no_event():
    w = world(Limits(audit_events=0))
    assert w.edit("SN-1", "debug", {"level": 5}) == "ok"
    rec = w.cloud.devices["SN-1"]
    assert rec.status["debug"] == DRIFTED             # e counts it
    assert not w.sizes["up.audit"] and not rec.audit and rec.lost == 0
    w.resolve("SN-1", "debug", "adopt")
    assert rec.status["debug"] == OK
    w.check()                                          # the audit invariant expects none


# --- The audit in batches ------------------------------------------------------------------

def test_a_long_audit_queue_goes_in_batches_that_each_fit_one_packet_in_order():
    w = world(Limits(audit_events=500, domain_bytes=512, max_packet=1024))
    w.disconnect("SN-1")
    lic = w.licence("SN-1", ["debug"])
    dev = w.devices["SN-1"]
    for i in range(200):
        w.now += 1
        assert dev.local_edit("debug", dcbor.encode({"level": i % 5}), lic, w.now) == "ok"
    w.connect("SN-1")
    sizes = w.sizes["up.audit"]
    assert len(sizes) > 10 and max(sizes) <= 1024
    rec = w.cloud.devices["SN-1"]
    assert sorted(rec.audit) == list(range(1, 201)) and rec.lost == 0
    assert not dev.flash["audit"]
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_batches_arrive_complete_under_loss_and_duplicates():
    for seed in range(20):
        w = world(Limits(audit_events=64, domain_bytes=512, max_packet=1024), Faults(duplicate=0.2, loss=0.2), seed=seed)
        w.disconnect("SN-1")
        lic = w.licence("SN-1", ["debug"])
        dev = w.devices["SN-1"]
        for i in range(100):                          # 36 overwritten while offline
            w.now += 1
            dev.local_edit("debug", dcbor.encode({"level": i % 5}), lic, w.now)
        w.connect("SN-1")
        w.faults = Faults()
        w.run()
        rec = w.cloud.devices["SN-1"]
        assert len(rec.audit) == 64 and rec.lost == 36, seed
        w.resolve("SN-1", "debug", "adopt")
        w.check()


# --- The licence verifier and the reason code ------------------------------------------------

def test_the_integrators_verifier_decides_and_gives_the_licence_id():
    w = world(Limits())
    dev = w.devices["SN-1"]
    dev.verifier = lambda licence, device, domain, now: (
        ("badge-7", "ok") if licence == b"badge 7" else (None, "unknown badge"))
    assert dev.local_edit("debug", dcbor.encode({"level": 5}), b"someone", w.now) == "unknown badge"
    assert dev.local_edit("debug", dcbor.encode({"level": 5}), b"badge 7", w.now) == "ok"
    w.run()
    assert [e["licence"] for e in w.cloud.devices["SN-1"].audit.values()] == ["badge-7"]


def test_a_licence_id_longer_than_the_audit_keeps_is_refused():
    w = world(Limits(licence_id_bytes=8))
    assert w.edit("SN-1", "debug", {"level": 5}, w.licence("SN-1", ["debug"], licence_id="a-long-licence")) \
        == "licence id"
    assert w.edit("SN-1", "debug", {"level": 5}, w.licence("SN-1", ["debug"], licence_id="short")) == "ok"


def test_the_reason_code_is_passed_through_or_left_out():
    w = world(Limits())
    w.edit("SN-1", "debug", {"level": 5}, reason=3)
    assert [e.get("reason") for e in w.cloud.devices["SN-1"].audit.values()] == [3]
    w = world(Limits(reasons=False))
    w.edit("SN-1", "debug", {"level": 5}, reason=3)
    assert [e.get("reason") for e in w.cloud.devices["SN-1"].audit.values()] == [None]
