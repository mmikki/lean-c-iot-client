"""Phase 1: the model's happy paths, on the client's own domains."""

import pytest

import dcbor
from cloud import CONFLICT, DRIFTED, OK, UNKNOWN_BASE
from recon import EMPTY_HASH, licence_verifier, h
from sim import DEFAULTS, World


@pytest.fixture
def world():
    return World()


def statuses(world, serial):
    return world.cloud.devices[serial].status


# --- Manufacture ----------------------------------------------------------------

def test_a_device_with_its_factory_profile_is_in_step_at_once(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.check()
    assert set(statuses(world, "SN-1").values()) == {OK}
    assert world.sizes.get("down.change") is None   # nothing to send


def test_a_device_without_configuration_gets_its_profile_from_the_cloud(world):
    world.manufacture("SN-1", write=False)
    dev = world.devices["SN-1"]
    assert {d: dev.entry(d)["content"] for d in dev.flash["domains"]} == dict.fromkeys(DEFAULTS, EMPTY_HASH)
    world.connect("SN-1")
    world.check()
    assert len(world.sizes["down.change"]) == 4
    assert world.content_of("SN-1", "telemetry") == DEFAULTS["telemetry"][1]


# --- Changes from the cloud ---------------------------------------------------------

def test_a_change_from_the_cloud_is_applied_when_its_expected_state_holds(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.desire("SN-1", "telemetry", {"enabled": True, "interval_s": 10})
    world.check()
    assert world.content_of("SN-1", "telemetry")["interval_s"] == 10


def test_a_change_waits_while_the_device_is_offline_and_goes_on_its_return(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.disconnect("SN-1")
    world.desire("SN-1", "debug", {"level": 4})
    world.connect("SN-1")
    world.check()
    assert world.content_of("SN-1", "debug") == {"level": 4}


# --- Local edits, and drift ---------------------------------------------------------

def test_a_local_edit_is_reported_fetched_and_marked_as_drift(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    assert world.edit("SN-1", "mqtt", {**DEFAULTS["mqtt"][1], "keep_alive_s": 30}) == "ok"
    assert statuses(world, "SN-1")["mqtt"] == DRIFTED
    assert world.needing_agent() == [("SN-1", "mqtt", DRIFTED)]
    rec = world.cloud.devices["SN-1"]
    assert [e["licence"] for e in rec.audit.values()] == ["lic-1"]
    assert len(world.sizes["down.fetch"]) == 1 and len(world.sizes["up.content"]) == 1
    world.check(settled=False)


def test_an_edit_made_offline_is_found_at_the_next_connection(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.disconnect("SN-1")
    assert world.edit("SN-1", "debug", {"level": 5}) == "ok"
    world.connect("SN-1")
    assert statuses(world, "SN-1")["debug"] == DRIFTED
    world.check(settled=False)


def test_drift_adopted_makes_the_edit_the_managed_version(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.edit("SN-1", "debug", {"level": 5})
    world.resolve("SN-1", "debug", "adopt")
    world.check()
    assert world.content_of("SN-1", "debug") == {"level": 5}
    d = world.devices["SN-1"].flash["domains"]["debug"]
    assert (d["n"], d["e"]) == (1, 0)
    bases = world.cloud.devices["SN-1"].bases["debug"]
    assert bases[1] == (1, h(dcbor.encode({"level": 5})))   # the base of n
    assert sorted(bases) == [0, 1]                          # and the factory's, kept


def test_drift_reverted_brings_the_base_back(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.edit("SN-1", "debug", {"level": 5})
    world.resolve("SN-1", "debug", "revert")
    world.check()
    assert world.content_of("SN-1", "debug") == {"level": 3}


def test_drift_replaced_with_a_version_that_includes_the_fix(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.edit("SN-1", "debug", {"level": 5})
    world.resolve("SN-1", "debug", "replace", {"level": 4})
    world.check()
    assert world.content_of("SN-1", "debug") == {"level": 4}


def test_the_cloud_doesnt_send_a_change_over_a_drifted_domain(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.edit("SN-1", "debug", {"level": 5})
    world.desire("SN-1", "debug", {"level": 2})
    assert world.content_of("SN-1", "debug") == {"level": 5}
    assert statuses(world, "SN-1")["debug"] == DRIFTED


# --- Licences -------------------------------------------------------------------------

def test_an_edit_needs_a_licence_for_this_device_this_domain_and_now(world):
    world.manufacture("SN-1")
    world.manufacture("SN-2")
    world.connect("SN-1")
    value = {"level": 5}
    assert world.edit("SN-1", "debug", value, world.licence("SN-2", ["debug"])) == "device"
    assert world.edit("SN-1", "debug", value, world.licence("SN-1", ["mqtt"])) == "domain"
    assert world.edit("SN-1", "debug", value, world.licence("SN-1", ["debug"], valid_s=-1)) == "expired"
    forged = bytearray(world.licence("SN-1", ["debug"]))
    forged[-1] ^= 1
    assert world.edit("SN-1", "debug", value, bytes(forged)) == "signature"
    assert world.edit("SN-1", "debug", {"level": "high"}) == "invalid"
    assert world.devices["SN-1"].flash["edits"] == 0
    world.check()


def test_the_clock_going_back_past_the_last_trusted_time_stops_edits(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    assert world.edit("SN-1", "debug", {"level": 5}) == "ok"
    world.now -= 3600
    assert world.edit("SN-1", "debug", {"level": 6}, world.licence("SN-1", ["debug"], valid_s=7200)) == "clock"


# --- Firmware updates ---------------------------------------------------------------------

def update(world, serial, firmware):
    world.disconnect(serial)
    world.devices[serial].firmware_update(firmware)
    world.connect(serial)


def test_a_compatible_schema_keeps_the_content(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    before = world.hash_of("SN-1", "telemetry")
    update(world, "SN-1", {"telemetry": 2, "fwd": 1, "mqtt": 1, "debug": 1})
    assert world.hash_of("SN-1", "telemetry") == before
    world.check()
    assert "down.fetch" not in world.sizes


def test_an_incompatible_schema_is_converted_on_both_sides_without_a_fetch(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    update(world, "SN-1", {"telemetry": 3, "fwd": 1, "mqtt": 1, "debug": 1})
    assert world.content_of("SN-1", "telemetry") == {"enabled": True, "interval_ms": 60000}
    world.check()
    assert "down.fetch" not in world.sizes
    assert world.cloud.devices["SN-1"].desired["telemetry"][0] == 3   # the cloud converted its intent too


def test_a_drifted_domain_converted_stays_drifted_and_can_be_adopted(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.edit("SN-1", "telemetry", {"enabled": True, "interval_s": 5})
    update(world, "SN-1", {"telemetry": 3, "fwd": 1, "mqtt": 1, "debug": 1})
    dev = world.devices["SN-1"].flash["domains"]["telemetry"]
    assert dev["schema"] == 3 and dev["e"] == 1   # the cloud converts its record of the base
    assert statuses(world, "SN-1")["telemetry"] == DRIFTED
    world.resolve("SN-1", "telemetry", "adopt")
    world.check()
    assert world.content_of("SN-1", "telemetry") == {"enabled": True, "interval_ms": 5000}


# --- A base the cloud doesn't know ---------------------------------------------------------

def out_of_step(world, serial):
    """A device from a factory out of step with this cloud: its debug
    domain's base is a content the cloud never had."""
    rogue = World()
    rogue.cloud.add_profile("gateway", "default", {**DEFAULTS, "debug": (1, {"level": 1})})
    dev = rogue.manufacture(serial)
    dev.verifier = licence_verifier(world.licensing.public)
    world.devices[serial] = dev
    # What the factory says it wrote: the cloud's profile, not what it did write.
    world.cloud.manufactured(serial, "gateway", "default",
                             {d: (1, c) for d, (_, c) in world.cloud.profiles[("gateway", "default")].items()})
    return dev


def test_an_unknown_base_without_edits_is_flagged_to_the_agent(world):
    # Content is base, so the cloud learns the bytes by fetching them, but
    # it never delivered them: a sign of a broken factory flow (owner,
    # 2026-12-13). The agent adopts what the factory wrote, or reverts it,
    # which gives the desired version: the base isn't needed (phase 3).
    out_of_step(world, "SN-1")
    out_of_step(world, "SN-2")
    world.connect("SN-1")
    world.connect("SN-2")
    assert len(world.sizes["down.fetch"]) == 1   # the same bytes on SN-2: known by their hash
    assert world.needing_agent() == [("SN-1", "debug", UNKNOWN_BASE), ("SN-2", "debug", UNKNOWN_BASE)]
    world.resolve("SN-1", "debug", "adopt")
    world.resolve("SN-2", "debug", "revert")
    world.check()
    assert world.content_of("SN-1", "debug") == {"level": 1}
    assert world.content_of("SN-2", "debug") == {"level": 3}


def test_an_unknown_base_under_local_edits_waits_for_the_agent(world):
    dev = out_of_step(world, "SN-1")
    dev.local_edit("debug", dcbor.encode({"level": 5}), world.licence("SN-1", ["debug"]), world.now)
    world.connect("SN-1")
    assert statuses(world, "SN-1")["debug"] == UNKNOWN_BASE
    world.resolve("SN-1", "debug", "replace", {"level": 3})
    world.check()


def test_a_change_meeting_local_edits_is_refused_and_a_conflict(world):
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.disconnect("SN-1")
    world.desire("SN-1", "debug", {"level": 2})       # queued, expecting no local edits
    world.devices["SN-1"].local_edit("debug", dcbor.encode({"level": 5}),
                                     world.licence("SN-1", ["debug"]), world.now)
    world.connect("SN-1")
    assert statuses(world, "SN-1")["debug"] == CONFLICT
    world.resolve("SN-1", "debug", "replace", {"level": 2})
    world.check()


def test_an_edit_back_to_the_base_is_still_drift(world):
    # The technician's count, e, says so; the content alone can't (phase 2,
    # finding 4).
    world.manufacture("SN-1")
    world.connect("SN-1")
    world.edit("SN-1", "debug", {"level": 5})
    world.edit("SN-1", "debug", {"level": 3})        # the base's bytes again
    entry = world.devices["SN-1"].entry("debug")
    base = world.cloud.base(world.cloud.devices["SN-1"], "debug", 1, entry["n"])
    assert entry["content"] == base and entry["e"] == 2
    assert statuses(world, "SN-1")["debug"] == DRIFTED
    world.desire("SN-1", "debug", {"level": 1})       # waits for the agent
    assert world.content_of("SN-1", "debug") == {"level": 3}
