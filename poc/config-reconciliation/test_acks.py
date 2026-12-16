"""Acknowledgements by the application, as in the simple model: every
message is QoS 0, and each is resent until its answer comes. The cloud
receives a report, records it, and acknowledges it only once the write
has succeeded."""

import dcbor
from cloud import DRIFTED, OK, PENDING, REJECTED, UNKNOWN_BASE
from recon import BLOCK, FIRST_REPORT, h
from sim import Faults, World, life


def world() -> World:
    w = World()
    w.manufacture("SN-1")
    w.connect("SN-1")
    return w


def test_a_report_is_acknowledged_and_forgotten_by_the_device():
    w = world()
    assert w.sizes["down.state/ack"]
    assert not w.devices["SN-1"].unacked


def test_a_lost_report_is_resent_until_acknowledged():
    w = world()
    dev = w.devices["SN-1"]
    dev.local_edit("debug", dcbor.encode({"level": 5}), w.licence("SN-1", ["debug"]), w.now)
    dev.out.clear()                                     # the report and the audit, lost
    assert dev.unacked
    w.run()                                             # quiet, then the resend timers
    assert not dev.unacked
    assert w.cloud.devices["SN-1"].status["debug"] == "drifted"
    assert len(w.cloud.devices["SN-1"].audit) == 1
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_a_failed_database_write_is_not_acknowledged_and_the_report_comes_again():
    w = world()
    dev = w.devices["SN-1"]
    acks = len(w.sizes["down.state/ack"])
    w.failing_writes = 1
    w.edit("SN-1", "debug", {"level": 5})               # the report's write fails; the audit's doesn't
    assert not dev.unacked                              # resent, then stored and acknowledged
    assert len(w.sizes["down.state/ack"]) == acks + 1   # once: nothing for the failed write
    assert len(w.sizes["up.state"]) >= 3                # the first report, the failed one's resend
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_a_report_already_recorded_is_acknowledged_again():
    w = world()
    dev = w.devices["SN-1"]
    full = w.sizes["up.state"][0]
    first = dcbor.encode({"v": 1, "seq": FIRST_REPORT, "full": True, **life(w, "SN-1"),
                          "domains": {d: dev.entry(d) for d in dev.flash["domains"]}})
    assert len(first) == full
    acks = len(w.sizes["down.state/ack"])
    w.up["SN-1"].append(("state", first))                          # its acknowledgement was lost; it comes again
    w.run()
    assert len(w.sizes["down.state/ack"]) == acks + 1
    assert w.cloud.stale == len(dev.flash["domains"])   # recorded once: each domain an old entry now
    w.check()


def test_a_lost_change_is_resent_by_the_cloud_while_the_device_stays_connected():
    w = world()
    w.cloud.desire("SN-1", "debug", 1, {"level": 4})
    w._collect()
    w.down["SN-1"].clear()                              # lost on its way
    assert w.cloud.devices["SN-1"].status["debug"] == PENDING
    w.run()
    assert w.content_of("SN-1", "debug") == {"level": 4}
    assert w.cloud.devices["SN-1"].status["debug"] == OK
    w.check()


def test_a_resent_change_already_applied_is_answered_not_refused():
    w = world()
    w.cloud.desire("SN-1", "debug", 1, {"level": 4})
    change = w.cloud.out[0][2]
    w.run()
    w.devices["SN-1"].receive("change", change)         # the cloud's resend, after the answer was lost
    kind, answer = w.devices["SN-1"].out[-1]
    assert kind == "state" and "rejected" not in answer and answer["domains"]["debug"]["n"] == change["n"]
    w.run()
    w.check()


def test_a_fetch_for_content_the_device_no_longer_has_is_answered_with_its_state():
    """The cloud's view is old, as the newer report was lost: the device
    answers with its state, and the cloud asks for the right content."""
    w = world()
    dev = w.devices["SN-1"]
    dev.local_edit("debug", dcbor.encode({"level": 5}), w.licence("SN-1", ["debug"]), w.now)
    w.run()
    w.resolve("SN-1", "debug", "adopt")
    dev.local_edit("debug", dcbor.encode({"level": 1}), w.licence("SN-1", ["debug"], licence_id="l2"), w.now)
    report = [m for kind, m in dev.out if kind == "state"][0]
    w.cloud.receive("SN-1", "state", report)                     # the cloud sees level 1 and fetches it ...
    dev.local_edit("debug", dcbor.encode({"level": 2}), w.licence("SN-1", ["debug"], licence_id="l3"), w.now)
    dev.out.clear()                                     # ... but the report of level 2 is lost
    w.run()
    assert w.cloud.devices["SN-1"].view["debug"]["content"] == w.hash_of("SN-1", "debug")
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_messages_lost_at_random_still_converge():
    for seed in range(1, 51):
        w = World(faults=Faults(loss=0.3, db_failure=0.2), seed=seed)
        w.manufacture("SN-1")
        w.connect("SN-1")
        w.edit("SN-1", "debug", {"level": 5})
        w.desire("SN-1", "telemetry", {"enabled": False, "interval_s": 60})
        w.resolve("SN-1", "debug", "adopt")
        w.faults = Faults()
        w.run()
        w.check()


# --- What the cleanup of the messages needed ---------------------------------------------

def test_an_invalid_change_is_rejected_once_and_waits_for_the_agent():
    """The state can't show a change refused for itself: the report says
    so, or the cloud would resend it forever."""
    w = world()
    w.desire("SN-1", "debug", {"level": "loud"})        # not valid in debug's schema
    assert len(w.sizes["down.change"]) == 1
    assert w.cloud.devices["SN-1"].status["debug"] == REJECTED
    assert "debug" not in w.cloud.devices["SN-1"].desired
    w.resolve("SN-1", "debug", "replace", {"level": 2})
    w.check()
    assert w.content_of("SN-1", "debug") == {"level": 2}


def test_a_missing_record_of_the_base_is_an_unknown_base():
    """A cloud database restored from before change 1: the device's n has
    no record."""
    w = world()
    w.desire("SN-1", "debug", {"level": 4})
    w.cloud.devices["SN-1"].bases["debug"] = {}         # restored without it
    w.edit("SN-1", "debug", {"level": 5})
    assert w.cloud.devices["SN-1"].status["debug"] == UNKNOWN_BASE
    w.resolve("SN-1", "debug", "replace", {"level": 3})
    w.check()


def test_a_record_the_audit_contradicts_is_an_unknown_base():
    """A wrong record of change 1: the first edit's content before isn't
    it. Without the audit, it would look like plain drift."""
    w = world()
    w.desire("SN-1", "debug", {"level": 4})
    rec = w.cloud.devices["SN-1"]
    rec.bases["debug"][1] = (1, h(b"\xa0"))              # wrong: the device had level 4
    w.edit("SN-1", "debug", {"level": 5})
    assert rec.status["debug"] == UNKNOWN_BASE
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_a_record_that_agrees_is_plain_drift():
    w = world()
    w.desire("SN-1", "debug", {"level": 4})
    w.edit("SN-1", "debug", {"level": 5})
    assert w.cloud.devices["SN-1"].status["debug"] == DRIFTED
    assert not w.cloud.devices["SN-1"].contradicted


# --- Resending what the domains have now, numbered by blocks (2026-12-14) ------------------

def test_a_resend_carries_what_the_domain_has_now_in_a_new_report():
    """No copy of the lost report: the timer sends the domain's current
    state, which already holds the edit made since."""
    w = world()
    dev = w.devices["SN-1"]
    lic = w.licence("SN-1", ["debug"])
    dev.local_edit("debug", dcbor.encode({"level": 5}), lic, w.now)
    dev.local_edit("debug", dcbor.encode({"level": 6}), lic, w.now)
    lost = [m for k, m in dev.out if k == "state"]
    dev.out.clear()                                     # both reports, and the audit, lost
    assert dev.unacked
    assert dev.resend()
    again = [m for k, m in dev.out if k == "state"]
    assert len(again) == 1 and again[0]["seq"] > lost[-1]["seq"]
    assert again[0]["domains"]["debug"]["e"] == 2       # the edits since, not the first report's 1
    w.run()
    assert not dev.unacked
    assert w.cloud.devices["SN-1"].view["debug"]["e"] == 2


def test_an_acknowledgement_of_an_older_report_clears_nothing_reported_since():
    w = world()
    dev = w.devices["SN-1"]
    lic = w.licence("SN-1", ["debug"])
    dev.local_edit("debug", dcbor.encode({"level": 5}), lic, w.now)
    first = next(m for k, m in dev.out if k == "state")
    dev.local_edit("debug", dcbor.encode({"level": 6}), lic, w.now)
    dev.out.clear()
    dev.receive("state/ack", {"v": 1, "seq": first["seq"]})   # the older report's
    assert dev.unacked                                  # the newer one still waits
    w.run()
    assert not dev.unacked
    w.check(settled=False)


def test_report_numbers_rise_across_a_restart_and_storage_is_written_once_a_start():
    w = world()
    dev = w.devices["SN-1"]
    block = dev.flash["report_block"]
    for level in range(20):
        w.edit("SN-1", "debug", {"level": level % 5})
    assert dev.flash["report_block"] == block           # twenty reports, no write of the counter
    seqs = [s for s in w.cloud.devices["SN-1"].seq.values()]
    w.restart("SN-1")
    assert dev.flash["report_block"] == block + 1       # one write, at the start
    w.connect("SN-1")
    assert min(w.cloud.devices["SN-1"].seq.values()) > max(seqs)   # not taken for late copies
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_a_block_that_runs_out_takes_the_next():
    w = world()
    dev = w.devices["SN-1"]
    block = dev.flash["report_block"]
    dev.count = BLOCK - 2                               # as if 65,534 reports were sent
    seqs = []
    for level in range(3):
        w.edit("SN-1", "debug", {"level": level})
        seqs.append(w.cloud.devices["SN-1"].seq["debug"])
    assert dev.flash["report_block"] == block + 1
    assert seqs == [block * BLOCK + BLOCK - 1, (block + 1) * BLOCK + 1, (block + 1) * BLOCK + 2]
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_a_lost_rejection_costs_one_more_round():
    """The report that says a change was rejected is lost; the resend has
    only the state. The cloud sends the change again, and the device
    rejects it again."""
    w = world()
    w.cloud.desire("SN-1", "debug", 1, {"level": "loud"})
    w._collect()
    w.step()                                            # the change arrives: rejected
    w._collect()
    w.up["SN-1"].clear()                                # the report that says so, lost
    w.run()
    assert w.cloud.devices["SN-1"].status["debug"] == REJECTED
    assert len(w.sizes["down.change"]) == 2
    w.resolve("SN-1", "debug", "replace", {"level": 2})
    w.check()
