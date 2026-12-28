"""The trial of a new version, the way back, the counter, and the power cut
at each step (docs/api-design.md, 40.6, 40.7 and 40.11): whatever happens to
an update, the device comes back with a whole version, says which one, and
takes the next order."""

from __future__ import annotations

import pytest
from chip import COUNTER, PAGE, ROW, counter_row
from test_bootloader import damaged
from test_restart import CUT_EXIT
from updatable import refused, report

pytestmark = pytest.mark.needs("host-flash")

HANGS = b"\xfe\xe7"  # b .
CRASHES = b"\x00\xde"  # udf #0
USAGE_FAULT = 93  # QEMU's end (boards/mps2-an386/startup.c); on a board, a reset


def back(updatable, version: str = "1.1.0", id: str = "u-42") -> None:
    """The old version runs, says so, and an update still works."""
    app = updatable.registered(timeout=60)
    assert (app["version"], app["update"]) == ("1.0.0", report(version, "went_back", id))
    updatable.offer(version)
    updatable.update(version, id="u-again")


@pytest.mark.parametrize("fault", ["not answered", "not connected", "hangs", "crashes", "power cut"])
def test_a_version_that_does_not_work_goes_back(fault, updatable, device, handler, link, journal):
    updatable.start(trial=8, watchdog=5000)
    before = updatable.chip.place("A")
    updatable.offer("1.1.0", first={"hangs": HANGS, "crashes": CRASHES}.get(fault))
    device.expected_restarts += {"hangs": 1, "crashes": 0}.get(fault, 2 if fault != "power cut" else 1)
    if fault == "not answered":
        updatable.order("1.1.0")
        assert handler.registration(30)["app"]["update"] == report("1.1.0", "trial")
    elif fault == "not connected":
        updatable.order("1.1.0")
        journal.wait(lambda r: "boot: B 1.1.0" in str(r.attributes.get("line")), after=updatable.mark, timeout=30)
        link.refuse_connections()
        journal.wait(lambda r: "board: watchdog" in str(r.attributes.get("line")), after=updatable.mark, timeout=40)
        link.accept_connections()
    elif fault == "hangs":  # at once: only the boot loader's watchdog runs
        updatable.order("1.1.0")
    elif fault == "crashes":
        updatable.order("1.1.0")
        device.wait_for_exit(timeout=30, code=USAGE_FAULT)
        updatable.begin()
    elif fault == "power cut":
        updatable.order("1.1.0")
        assert handler.registration(30)["app"]["update"] == report("1.1.0", "trial")
        device.power_off()
        updatable.begin()
    back(updatable)
    assert updatable.chip.place("A") == before


def operations(size: int) -> int:
    """The flash operations of a download: the last page erased, each page
    erased, each piece written with the end of an uneven one, and the row that
    makes MCUboot consider it."""
    return 1 + -(-size // PAGE) + -(-size // 512) + (size % 512 > 16 and size % 16 != 0) + 1


@pytest.mark.parametrize("part", [0, 1, 2])
def test_a_power_cut_anywhere_in_the_download(part, updatable, device):
    """At chosen operations: the first ones, the last ones and some between.
    Each start is also the proof of the cut before it."""
    before = None  # as it is after its first start, which the boot loader notes
    data = updatable.offer("1.1.0")
    total = operations(len(data))
    cuts = sorted({1, 2, 3, 4, total // 4, total // 2, total * 3 // 4, total - 2, total - 1, total})[part::3]
    expected = None
    for n, cut in enumerate(cuts):
        app = updatable.start(chip_cut=cut)
        assert (app["version"], app.get("update")) == ("1.0.0", expected), cut
        before = before or updatable.chip.place("A")
        updatable.order("1.1.0", f"u-{n}")
        device.wait_for_exit(timeout=30, code=CUT_EXIT)
        assert updatable.chip.place("A") == before
        expected = report("1.1.0", "failed", f"u-{n}")
    app = updatable.start(chip_cut=total + 1)  # one more never comes: the count above is right
    assert (app["version"], app["update"]) == ("1.0.0", expected)
    updatable.update("1.1.0", id="u-last")


def test_a_power_cut_at_the_first_start_of_a_trial(updatable, device):
    """The boot loader's note of it, its only write here."""
    updatable.start()
    device.power_off()
    updatable.start(boot_cut=1)
    updatable.offer("1.1.0")
    updatable.order("1.1.0")
    device.wait_for_exit(timeout=30, code=CUT_EXIT)
    updatable.begin()
    back(updatable)


def test_a_power_cut_at_the_confirmation(updatable, device):
    """The row can't be written again: the device goes back rather than run a
    version whose proof is lost."""
    updatable.chip.put("B", updatable.signed("1.1.0", "B"))
    app = updatable.start(chip_cut=1)
    assert (app["version"], app["update"]) == ("1.1.0", report("1.1.0", "trial", "-"))
    device.wait_for_exit(timeout=10, code=CUT_EXIT)
    updatable.begin()
    back(updatable, id="-")


def test_the_old_version_is_the_rescue_and_says_so(updatable, device):
    updatable.start()
    updatable.offer("1.1.0")
    updatable.update("1.1.0")
    device.power_off()
    updatable.chip.put("B", damaged(updatable.chip.place("B")))
    updatable.runs = "A"
    updatable.begin()
    back(updatable)


def test_a_counter_that_can_not_be_raised_any_more(updatable):
    """What would need it is refused at once; the rest is updated as ever."""
    updatable.chip.write(COUNTER, counter_row(1) * (PAGE // ROW))
    updatable.chip.put("A", updatable.signed("1.0.0", "A", confirm=True, counter=1))
    updatable.start()
    updatable.offer("1.1.0", counter=2)
    updatable.order("1.1.0")
    refused(updatable, "1.1.0")
    updatable.offer("1.2.0", counter=1)
    updatable.update("1.2.0", id="u-43")


def test_a_security_fix_shuts_the_old_ones_out(updatable, device, journal):
    """From the first start after its confirmation."""
    updatable.start()
    updatable.offer("1.1.0", counter=1)
    updatable.update("1.1.0")
    assert updatable.chip.read(COUNTER, 16) == b"\xff" * 16
    device.power_off()
    assert updatable.start()["update"] == report("1.1.0", "installed")
    assert updatable.chip.read(COUNTER, 4) == b"\x01\0\0\0"
    # The firmware can't read the counter, and knows it all the same: a release
    # that forgot the fix is refused without a restart.
    updatable.offer("1.2.0", counter=0)
    updatable.order("1.2.0", "u-43")
    refused(updatable, "1.2.0", id="u-43")
    # And with the fixed one damaged nothing starts, rather than the old one.
    device.power_off()
    updatable.chip.put("A", updatable.signed("1.0.0", "A", confirm=True))
    updatable.chip.put("B", damaged(updatable.chip.place("B")))
    device.expected_unstarted = 1
    updatable.begin()
    line = journal.wait(lambda r: "boot: nothing to start" in str(r.attributes.get("line")),
                        after=updatable.mark, timeout=15)  # fmt: skip
    assert line is not None
    device.power_off()
