"""The rebase: adopting a device's own content sends its hash, not its
bytes (phase 3, finding 2; the draft, 2.6)."""

import random

import dcbor
from cloud import CONFLICT, DRIFTED
from fleet import calibration, split
from recon import h
from sim import FIRMWARE_1, World


def adopted(world, serial, domain):
    world.resolve(serial, domain, "adopt")
    return world.sizes["down.change"][-1]


def test_adopting_sends_a_rebase_without_the_content():
    w = World()
    w.manufacture("SN-1")
    w.connect("SN-1")
    w.edit("SN-1", "mqtt", {"keep_alive_s": 30, "backoff_min_ms": 500, "backoff_max_ms": 30000,
                            "refused_delay_s": 300})
    sent = []
    w.cloud._send = lambda serial, msg, send=w.cloud._send: (sent.append(msg), send(serial, msg))
    w.resolve("SN-1", "mqtt", "adopt")
    assert [m for m in sent if m["t"] == "change"] == [
        {"t": "change", "id": sent[0]["id"], "domain": "mqtt", "schema": 1, "n": 1, "expect": [0, 1],
         "rebase": w.hash_of("SN-1", "mqtt")}]
    w.check()
    d = w.devices["SN-1"].flash["domains"]["mqtt"]
    assert d["base"] == [1, h(d["content"])] and (d["n"], d["e"]) == (1, 0)


def test_a_rebase_for_another_content_is_refused():
    w = World()
    w.manufacture("SN-1")
    w.connect("SN-1")
    dev = w.devices["SN-1"]
    before = dict(dev.flash["domains"]["debug"])
    dev.receive({"t": "change", "id": 99, "domain": "debug", "schema": 1, "n": 1, "expect": [0, 0],
                 "rebase": b"\x00" * 16})
    assert dev.flash["domains"]["debug"] == before
    assert dev.out[-1]["result"] == "refused"


def test_a_rebase_that_meets_a_new_edit_is_refused_and_a_conflict():
    w = World()
    w.manufacture("SN-1")
    w.connect("SN-1")
    w.edit("SN-1", "debug", {"level": 5})
    w.disconnect("SN-1")
    w.cloud.resolve("SN-1", "debug", "adopt")              # offline: at QoS 0, nothing holds it
    w.run()
    w.devices["SN-1"].local_edit("debug", dcbor.encode({"level": 1}), w.licence("SN-1", ["debug"]), w.now)
    w.connect("SN-1")                                       # [0, 2] now, not the [0, 1] it expects
    assert w.cloud.devices["SN-1"].status["debug"] == CONFLICT
    assert w.content_of("SN-1", "debug") == {"level": 1}
    w.check(settled=False)


def test_adopting_a_recalibration_costs_a_small_message_whatever_its_size():
    w = World()
    own = split(calibration(random.Random(1)))
    w.manufacture("SN-1", firmware={**FIRMWARE_1, **{d: 1 for d in own}}, own=own)
    w.connect("SN-1")
    new = split(calibration(random.Random(2)))
    lic = w.licence("SN-1", list(new))
    for domain, value in new.items():
        assert w.edit("SN-1", domain, value, lic) == "ok"
    assert w.cloud.devices["SN-1"].status["cal0"] == DRIFTED
    content = len(w.devices["SN-1"].flash["domains"]["cal0"]["content"])
    size = adopted(w, "SN-1", "cal0")
    assert content > 900 and size < 100
    adopted(w, "SN-1", "cal1")
    w.check()
    assert w.content_of("SN-1", "cal0") == new["cal0"]
