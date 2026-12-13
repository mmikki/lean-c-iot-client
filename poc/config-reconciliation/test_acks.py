"""Acknowledgements by the application, as in the simple model: every
message is QoS 0, and each is resent until its answer comes. The cloud
receives a report, records it, and acknowledges it only once the write
has succeeded."""

import dcbor
from cloud import OK, PENDING
from sim import Faults, World


def world() -> World:
    w = World()
    w.manufacture("SN-1")
    w.connect("SN-1")
    return w


def test_a_report_is_acknowledged_and_forgotten_by_the_device():
    w = world()
    assert w.sizes["down.state_ack"]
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
    acks = len(w.sizes["down.state_ack"])
    w.failing_writes = 1
    w.edit("SN-1", "debug", {"level": 5})               # the report's write fails; the audit's doesn't
    assert not dev.unacked                              # resent, then stored and acknowledged
    assert len(w.sizes["down.state_ack"]) == acks + 1   # once: nothing for the failed write
    assert len(w.sizes["up.state"]) >= 3                # the first report, the failed one's resend
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_a_report_already_recorded_is_acknowledged_again():
    w = world()
    dev = w.devices["SN-1"]
    full = w.sizes["up.state"][0]
    first = dcbor.encode({"t": "state", "seq": 1, "full": True,
                          "domains": {d: dev.entry(d) for d in dev.flash["domains"]}})
    assert len(first) == full
    acks = len(w.sizes["down.state_ack"])
    w.up["SN-1"].append(first)                          # its acknowledgement was lost; it comes again
    w.run()
    assert len(w.sizes["down.state_ack"]) == acks + 1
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
    change = w.cloud.out[0][1]
    w.run()
    w.devices["SN-1"].receive(change)                   # the cloud's resend, after the answer was lost
    assert w.devices["SN-1"].out[-1]["result"] == "applied"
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
    report = [m for m in dev.out if m["t"] == "state"][0]
    w.cloud.receive("SN-1", report)                     # the cloud sees level 1 and fetches it ...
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
