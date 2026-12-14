"""The C device's storage (c/recon_device.c): records written whole, RAM
with only their headers. Power fails at every write of a scenario, with
that write done or not; the device restarts from what storage holds, and
the invariants must hold once it settles. And storage that refuses a
write leaves everything as it was."""

import pytest

import sim
from cdevice import CDevice, Storage
from recon import Limits
from sim import World

LIMITS = Limits(audit_events=2)   # small, so edits offline overwrite the audit's oldest


@pytest.fixture(autouse=True)
def c_device(monkeypatch):
    monkeypatch.setattr(sim, "Device", CDevice)


def settle(world: World, serial: str = "SN-1") -> None:
    """Power back if it failed: a restart from storage, and the device
    connects. Then whatever needs the agent is adopted."""
    if world.devices[serial].storage.off:
        world.restart(serial)
        world.connect(serial)
    while world.needing_agent():
        for s, domain, _ in world.needing_agent():
            world.resolve(s, domain, "adopt")
        if world.devices[serial].storage.off:
            world.restart(serial)
            world.connect(serial)


STEPS = [
    lambda w: w.edit("SN-1", "debug", {"level": 5}),          # drift, then adopted
    lambda w: w.desire("SN-1", "debug", {"level": 4}),        # a change
    lambda w: w.disconnect("SN-1"),
    lambda w: w.edit("SN-1", "telemetry", {"enabled": False}),   # offline: three edits, the audit holds two
    lambda w: w.edit("SN-1", "debug", {"level": 6}),
    lambda w: w.edit("SN-1", "debug", {"level": 7}),
    lambda w: w.connect("SN-1"),
    lambda w: w.devices["SN-1"].firmware_update({**w.devices["SN-1"].firmware, "telemetry": 2}),
    lambda w: (w.restart("SN-1"), w.connect("SN-1")),
    lambda w: w.desire("SN-1", "telemetry", {"enabled": False, "batch": 5}),
]


def run(cut: int | None = None, applied: bool = False) -> World:
    world = World(limits=LIMITS)
    dev = world.manufacture("SN-1")
    world.connect("SN-1")
    if cut is not None:
        dev.storage.cut = dev.storage.writes + cut
        dev.storage.applied = applied
    for step in STEPS:
        step(world)
        settle(world)
    world.run()
    settle(world)
    return world


def writes() -> int:
    world = World(limits=LIMITS)
    dev = world.manufacture("SN-1")
    world.connect("SN-1")
    start = dev.storage.writes
    for step in STEPS:
        step(world)
        settle(world)
    return dev.storage.writes - start


def test_the_scenario_without_a_power_failure():
    world = run()
    dev = world.devices["SN-1"]
    world.check()
    assert dev.flash["edits"] == 4 and dev.flash["lost"] == 1
    assert world.content_of("SN-1", "telemetry") == {"enabled": False, "batch": 5}


@pytest.mark.parametrize("applied", [False, True], ids=["before", "after"])
def test_power_fails_at_every_write(applied):
    total = writes()
    assert total > 15
    for cut in range(1, total + 1):
        world = run(cut, applied)
        try:
            world.check()
        except AssertionError as e:
            raise AssertionError(f"power failed at write {cut} of {total}, {'after' if applied else 'before'} it") from e


def test_an_edit_cut_short_between_its_event_and_its_domain_never_happened():
    world = World(limits=LIMITS)
    dev = world.manufacture("SN-1")
    world.connect("SN-1")
    before = world.content_of("SN-1", "debug")
    dev.storage.cut = dev.storage.writes + 2   # the event is written, the domain isn't
    world.edit("SN-1", "debug", {"level": 5})
    assert dev.storage.off
    world.restart("SN-1")
    assert world.content_of("SN-1", "debug") == before
    assert dev.flash["audit"] == [] and dev.flash["edits"] == 0   # the event is void
    world.connect("SN-1")
    world.check()
    assert world.cloud.devices["SN-1"].audit == {}


def test_a_write_storage_refuses_changes_nothing():
    world = World(limits=LIMITS)
    dev = world.manufacture("SN-1")
    world.connect("SN-1")
    before = dict(dev.flash["domains"]["debug"])
    dev.storage.refuse = {dev.storage.writes + 2}   # the domain's write
    assert dev.local_edit("debug", b"\xa1\x65level\x05", world.licence("SN-1", ["debug"]), world.now) == "storage"
    assert dev.flash["domains"]["debug"] == before
    assert dev.flash["audit"] == [] and dev.flash["edits"] == 0
    world.run()
    world.restart("SN-1")   # the void event stays void
    world.connect("SN-1")
    world.check()
    assert world.edit("SN-1", "debug", {"level": 5}) == "ok"
    settle(world)
    world.check()
    assert list(world.cloud.devices["SN-1"].audit) == [2]   # numbers aren't reused


def test_report_numbers_rise_across_restarts_and_a_lost_block_write():
    world = World(limits=LIMITS)
    dev = world.manufacture("SN-1")
    world.connect("SN-1")
    first = dev.flash["report_block"]
    world.restart("SN-1")
    assert dev.flash["report_block"] == first + 1
    dev.storage.refuse = {dev.storage.writes + 1}   # the next start can't write its block
    with pytest.raises(ValueError, match="storage"):
        dev.restart()
    world.restart("SN-1")
    assert dev.flash["report_block"] == first + 2
    world.connect("SN-1")
    world.check()


def test_ram_keeps_only_the_headers():
    """The device's RAM is the same for any domain size: contents are
    read from storage when fetched, rebased or reported in a dump."""
    small = CDevice("SN-1", sim.FIRMWARE_1, None, Limits(local_edits=False, audit_events=0, domain_bytes=128,
                                                       max_packet=1024))
    large = CDevice("SN-1", sim.FIRMWARE_1, None, Limits(local_edits=False, audit_events=0, domain_bytes=896,
                                                       max_packet=1024))
    assert small._lib.recon_test_size() == large._lib.recon_test_size()
    assert isinstance(small.storage, Storage)
