"""Phase 2: faults. Each design fix the randomised runs led to has its
own test here; then the randomised runs themselves."""

import pytest

import dcbor
from chaos import Run
from cloud import CONFLICT, DRIFTED, OK
from sim import World, life


@pytest.fixture
def world():
    w = World()
    w.manufacture("SN-1")
    w.connect("SN-1")
    return w


def status(world, domain):
    return world.cloud.devices["SN-1"].status[domain]


def test_a_lost_change_is_sent_again_at_the_next_connection(world):
    world.disconnect("SN-1")
    world.desire("SN-1", "debug", {"level": 4})
    assert not world.down["SN-1"]                  # at QoS 0, nothing held it
    world.connect("SN-1")
    world.check()
    assert world.content_of("SN-1", "debug") == {"level": 4}


def test_a_lost_answer_is_read_from_the_next_report(world):
    world.cloud.desire("SN-1", "debug", 1, {"level": 4})
    assert world.step()                               # the change arrives and is applied
    assert world.devices["SN-1"].out                  # its answer, not yet sent
    world.restart("SN-1")                             # ... lost
    assert status(world, "debug") == "pending"
    world.connect("SN-1")                             # the full report has the change's number
    world.check()
    assert world.content_of("SN-1", "debug") == {"level": 4}


def test_a_late_copy_of_an_old_report_is_ignored(world):
    dev = world.devices["SN-1"]
    world.edit("SN-1", "debug", {"level": 5})
    old = dcbor.encode({"v": 1, "seq": 1, "full": True, **life(world, "SN-1"),
                        "domains": {"debug": {**dev.entry("debug"), "content": b"\0" * 16}}})
    world.up["SN-1"].append(("state", old))
    world.run()
    assert world.cloud.stale == 1
    assert status(world, "debug") == DRIFTED


def test_a_change_resent_while_the_first_is_on_its_way_cant_undo_an_edit_back(world):
    """ABA: the cloud's timer resends change 1 as the device returns, and
    it is applied; the full report, sent before it, arrives after it, and
    the cloud sends change 2 for the counts before change 1. The
    technician edits back to the old bytes; change 2 is refused."""
    dev = world.devices["SN-1"]
    world.disconnect("SN-1")
    world.desire("SN-1", "debug", {"level": 4})            # change 1, lost: the device is away
    dev.connect()
    world._registered("SN-1", *dev.out.pop(0))              # the registration, first
    kind, full = dev.out.pop(0)                             # the full report, on its way
    world.cloud.resend("SN-1")                              # change 1 again
    world._collect()
    world.step()                                            # change 1 arrives, applied
    assert world.content_of("SN-1", "debug") == {"level": 4}
    world.cloud.receive("SN-1", kind, full)                 # the late full report: change 2
    change2 = world.cloud.out[-1][2]
    assert change2["n"] == 2 and change2["expect"] == [0, 0]
    dev.local_edit("debug", dcbor.encode({"level": 3}), world.licence("SN-1", ["debug"]), world.now)
    world.run()                                             # change 2 arrives: refused
    assert world.content_of("SN-1", "debug") == {"level": 3}
    assert status(world, "debug") in (DRIFTED, CONFLICT)   # by which report the cloud saw first
    world.check(settled=False)


def test_an_audit_queue_full_while_offline_counts_what_it_overwrote():
    w = World(audit_capacity=4)
    w.manufacture("SN-1")
    w.connect("SN-1")
    w.disconnect("SN-1")
    for level in range(10):
        w.now += 1
        assert w.edit("SN-1", "debug", {"level": level % 5}, w.licence("SN-1", ["debug"], licence_id=f"l{level}")) == "ok"
    w.connect("SN-1")
    rec = w.cloud.devices["SN-1"]
    assert (len(rec.audit), rec.lost) == (4, 6)
    assert sorted(rec.audit) == [7, 8, 9, 10]        # the newest kept
    w.resolve("SN-1", "debug", "adopt")
    w.check()


def test_a_restart_loses_reports_but_not_the_state(world):
    world.edit("SN-1", "mqtt", {"keep_alive_s": 30, "backoff_min_ms": 1000, "backoff_max_ms": 60000,
                                "refused_delay_s": 600})
    world.disconnect("SN-1")
    world.edit("SN-1", "debug", {"level": 1})
    world.restart("SN-1")
    world.connect("SN-1")
    assert status(world, "debug") == DRIFTED and status(world, "mqtt") == DRIFTED
    world.check(settled=False)


@pytest.mark.parametrize("seed", range(1, 301))
def test_random_runs_converge_and_keep_the_invariants(seed):
    Run(seed)()
