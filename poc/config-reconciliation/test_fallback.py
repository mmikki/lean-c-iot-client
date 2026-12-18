"""Step 19 (api-design.md, section 30): the client's mqtt domain falls
back when its content from the cloud keeps the device from being
answered. The device takes the change back, and every report of the
domain says which, until the next change is applied; the cloud holds the
domain for the agent and never sends that change again by itself."""

import os

import dcbor
import pytest
from cloud import OK, REJECTED
from recon import EMPTY, h
from sim import World

pytestmark = pytest.mark.skipif(os.environ.get("RECON_DEVICE") == "c",
                                reason="device.py's for now: the C device's fallback is api-design.md, 30b")

GOOD = {"keep_alive_s": 300, "backoff_min_ms": 1000, "backoff_max_ms": 60000, "refused_delay_s": 600}
BAD = {**GOOD, "keep_alive_s": 1200}   # over what the broker allows now


def world() -> World:
    w = World()
    w.manufacture("SN-1")
    w.connect("SN-1")
    return w


def cut_off(w: World, value: dict) -> None:
    """The cloud's change applied, then the connection lost before the next
    registration was answered, as often as the fallback needs."""
    w.desire("SN-1", "mqtt", value)
    w.disconnect("SN-1")


def test_content_on_trial_that_fails_is_taken_back_and_held_for_the_agent():
    w = world()
    dev = w.devices["SN-1"]
    rec = w.cloud.devices["SN-1"]
    w.desire("SN-1", "mqtt", GOOD)
    w.disconnect("SN-1")
    w.connect("SN-1")                                 # answered: GOOD passes
    assert "trial" not in dev.flash["domains"]["mqtt"]
    passed = dev.entry("mqtt")

    cut_off(w, BAD)
    bad_n = dev.flash["domains"]["mqtt"]["n"]
    assert dev.flash["domains"]["mqtt"]["trial"]["content"] == dcbor.encode(GOOD)
    assert dev.fall_back("mqtt") == "before"
    assert w.content_of("SN-1", "mqtt") == GOOD
    w.connect("SN-1")
    entry = rec.view["mqtt"]
    assert entry["rejected"] == bad_n and entry["n"] == passed["n"] and entry["content"] == passed["content"]
    assert rec.status["mqtt"] == REJECTED and "mqtt" not in rec.desired and "mqtt" not in rec.pending
    assert len(w.sizes["down.change"]) == 2           # GOOD and BAD: BAD never again

    w.disconnect("SN-1")
    w.connect("SN-1")                                  # the same report again: still held, nothing sent
    assert rec.status["mqtt"] == REJECTED and len(w.sizes["down.change"]) == 2

    w.resolve("SN-1", "mqtt", "replace", {**GOOD, "keep_alive_s": 600})
    assert "rejected" not in dev.entry("mqtt")         # a newer change applied: the cloud decided again
    w.check()


def test_content_that_had_passed_and_fails_goes_back_to_the_initial_content():
    w = world()
    dev = w.devices["SN-1"]
    rec = w.cloud.devices["SN-1"]
    w.desire("SN-1", "mqtt", GOOD)
    w.disconnect("SN-1")
    w.connect("SN-1")
    good_n = dev.flash["domains"]["mqtt"]["n"]
    w.disconnect("SN-1")                               # the broker's limit lowered since
    assert dev.fall_back("mqtt") == "initial"
    w.connect("SN-1")
    entry = rec.view["mqtt"]
    assert entry["n"] == 0 and entry["content"] == h(EMPTY) and entry["rejected"] == good_n
    assert rec.status["mqtt"] == REJECTED
    w.resolve("SN-1", "mqtt", "replace", GOOD)
    w.check()


def test_the_devices_own_content_isnt_taken_back():
    """n 0 is the factory's; local edits are a technician's, on site."""
    w = world()
    dev = w.devices["SN-1"]
    assert dev.fall_back("mqtt") == "none"
    w.edit("SN-1", "mqtt", GOOD)
    assert dev.fall_back("mqtt") == "none"
    assert "rejected" not in dev.entry("mqtt")


def test_a_trial_survives_a_restart_and_a_local_edit_ends_it():
    w = world()
    dev = w.devices["SN-1"]
    cut_off(w, BAD)
    w.restart("SN-1")
    assert "trial" in dev.flash["domains"]["mqtt"]     # in the domain's record
    w.edit("SN-1", "mqtt", GOOD)                       # the technician, on site
    assert "trial" not in dev.flash["domains"]["mqtt"]
    assert dev.fall_back("mqtt") == "none"


def test_a_second_change_on_trial_keeps_the_content_that_passed():
    w = world()
    dev = w.devices["SN-1"]
    cut_off(w, GOOD)                                   # never answered: still on trial
    w.connect("SN-1")
    assert "trial" not in dev.flash["domains"]["mqtt"]
    w.desire("SN-1", "mqtt", BAD)
    w.desire("SN-1", "mqtt", {**BAD, "keep_alive_s": 900})
    assert dev.flash["domains"]["mqtt"]["trial"]["content"] == dcbor.encode(GOOD)
    w.disconnect("SN-1")
    assert dev.fall_back("mqtt") == "before"
    assert w.content_of("SN-1", "mqtt") == GOOD
    w.connect("SN-1")
    assert w.cloud.devices["SN-1"].status["mqtt"] == REJECTED
    w.resolve("SN-1", "mqtt", "replace", GOOD)
    w.check()
    assert w.cloud.devices["SN-1"].status["mqtt"] == OK
