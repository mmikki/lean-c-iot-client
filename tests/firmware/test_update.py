"""A signed update of the firmware over MQTT (docs/api-design.md, section 40;
maintenance-guide.md, section 9): the order, the download, the check and the
report. The boot loader's own tests are test_bootloader.py's."""

from __future__ import annotations

import time

import pytest
from chip import PLACE_SIZE
from cryptography.hazmat.primitives import serialization as ser
from cryptography.hazmat.primitives.asymmetric import ec
from system_conftest import logged
from updatable import refused, report

pytestmark = pytest.mark.needs("host-flash")


@pytest.mark.parametrize("result", ["stored", "hold"], ids=["in service", "held"])
def test_an_update_runs_on_trial_and_stays(result, updatable, request):
    if result == "hold":
        request.getfixturevalue("policy")  # what a held device may do is enough
    assert updatable.start(result) == {"version": "1.0.0"}
    before = updatable.chip.place("A")
    data = updatable.offer("1.10.0")
    updatable.update("1.10.0", result)
    assert updatable.chip.place("A") == before  # the way back is as its maker built it
    assert updatable.chip.place("B")[: len(data)] == data
    asked = updatable.pieces.asked
    assert [q["at"] for q in asked] == list(range(0, len(data) + 1, 512))  # each piece once
    updatable.order("1.10.0")  # the same order: done once
    logged(updatable.journal, "app.maintenance", updatable.mark, order="done")

    updatable.device.power_off()
    assert updatable.start(result) == {"version": "1.10.0", "last_order": "u-42",
                                       "update": report("1.10.0", "installed")}  # fmt: skip
    # And back into the first place, which held the old one until now.
    updatable.offer("1.10.1")
    updatable.update("1.10.1", result, "u-43")


def test_an_updated_device_registers_after_a_power_cut_whatever_its_orders_are_called(updatable):
    """Its registration names the order twice, and an ID may have 32
    characters. One that doesn't fit is never sent: the device is connected
    then, and silent for good."""
    id, other, version = "a" * 32, "b" * 32, "9" * 32
    updatable.start()
    updatable.offer("1.10.0")
    updatable.update("1.10.0", id=id)
    updatable.device.power_off()
    assert updatable.start() == {"version": "1.10.0", "last_order": id, "update": report("1.10.0", "installed", id)}
    # The next is refused, and its version as long as one can be.
    updatable.order(version, other)
    refused(updatable, version, id=other)
    updatable.device.power_off()
    assert updatable.start()["update"] == report(version, "refused", other)


def foreign_key(tmp_path):
    path = tmp_path / "foreign.pem"
    path.write_bytes(ec.generate_private_key(ec.SECP256R1()).private_bytes(
        ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()))  # fmt: skip
    return path


WRONG = {
    "changed": lambda u, t: {},
    "another maker": lambda u, t: {"key": foreign_key(t)},
    "another model": lambda u, t: {"model": "00000000-0000-4000-8000-000000000001"},
    "another place": lambda u, t: {},
    "another version": lambda u, t: {},
}


@pytest.mark.parametrize("fault", WRONG)
def test_what_is_wrong_is_refused_without_a_restart(fault, updatable, tmp_path):
    updatable.start()
    before = updatable.chip.place("A")
    files = updatable.pieces.files
    data = updatable.offer("1.1.0", **WRONG[fault](updatable, tmp_path))
    if fault == "changed":
        files["1.1.0", "B"] = data[:70000] + bytes([data[70000] ^ 1]) + data[70001:]
    elif fault == "another place":
        files["1.1.0", "B"] = updatable.signed("1.1.0", "A", pad=False)
    elif fault == "another version":
        files["1.1.0", "B"] = updatable.signed("1.2.0", "B", pad=False)
    updatable.order("1.1.0")
    refused(updatable, "1.1.0")
    assert updatable.chip.place("A") == before
    if fault in ("another place", "another version"):
        assert len(updatable.pieces.asked) == 1  # the first piece shows it
        assert updatable.chip.place("B") == b"\xff" * PLACE_SIZE
    # A good one still works.
    updatable.offer("1.1.0")
    updatable.update("1.1.0", id="u-43")


def test_what_needs_no_download_asks_for_none(updatable):
    """The rescue is still whole after each."""
    updatable.chip.put("B", updatable.signed("0.9.0", "B", confirm=True))
    before = updatable.chip.place("B")
    updatable.start()
    updatable.order("1.0.0", "u-1")
    assert updatable.registered()["update"] == report("1.0.0", "installed", "u-1")
    for n, version in enumerate(("0.9.0", "1.0", "01.1.0", "1.1.0-rc1", "300.0.0"), start=2):
        updatable.order(version, f"u-{n}")
        refused(updatable, version, id=f"u-{n}")
        time.sleep(1.1)  # each counts, and with orders_every=1 a second gives one back
    assert not updatable.pieces.asked
    updatable.order("7.7.7", "u-9")  # nobody has it
    refused(updatable, "7.7.7", "failed", "u-9")
    assert updatable.chip.place("B") == before


def test_pieces_lost_late_repeated_and_wrong(updatable):
    """The image is right all the same."""
    lost = {3, 40}

    def spoil(n: int, topic: str, data: bytes) -> list[tuple[str, bytes]]:
        base, at = topic.rsplit("/", 1)
        if n in lost:
            return []
        if n % 4 != 0:
            return [(topic, data)]
        return [
            (f"{base}/{int(at) + 512}", b"\x00" * 512),  # not asked for
            (topic.replace("/B/", "/A/"), b"\x00" * 512),
            (topic, data.ljust(513, b"\x00")),  # too long
            (topic, data),
            (topic, b"\x00" * len(data)),  # it has this one
        ]

    updatable.pieces.spoil = spoil
    updatable.start()
    updatable.offer("1.1.0")
    updatable.update("1.1.0")


def test_a_lost_connection_goes_on_from_where_it_was(updatable, link):
    updatable.start()
    data = updatable.offer("1.1.0")
    cut = []

    def spoil(n: int, topic: str, data: bytes) -> list[tuple[str, bytes]]:
        if n == 100 and not cut:
            cut.append(n)
            link.drop_connections()
        return [(topic, data)]

    updatable.pieces.spoil = spoil
    updatable.device.expected_restarts = 1
    updatable.order("1.1.0")
    assert updatable.registered()["update"] == report("1.1.0", "installing")
    assert updatable.registered()["update"] == report("1.1.0", "trial")
    assert updatable.registered()["update"] == report("1.1.0", "installed")
    assert len(updatable.pieces.asked) <= len(data) // 512 + 1 + 2  # not from the start


def test_a_new_connection_asks_only_when_it_is_answered(updatable, link, handler, journal):
    updatable.start()
    updatable.offer("1.1.0")
    updatable.pieces.spoil = lambda n, topic, data: [(topic, data)] if n < 100 else []
    updatable.order("1.1.0")
    journal.wait(lambda r: len(updatable.pieces.asked) == 100, after=updatable.mark, timeout=15)
    link.drop_connections()
    registration = handler.registration(30)
    time.sleep(1)  # it is subscribed long before
    asked = len(updatable.pieces.asked)
    assert asked == 100
    handler.ack(registration["req"], "stored", None)
    journal.wait(lambda r: len(updatable.pieces.asked) > asked, after=updatable.mark, timeout=10)
    assert updatable.pieces.asked[-1] == updatable.pieces.asked[asked - 1]  # at once, and the same piece


def test_an_update_needs_no_storage(updatable):
    """A device that can't write its storage can still be cured by an update.
    What it can't tell afterwards is which order it was."""
    updatable.start()
    updatable.device.power_off()
    assert updatable.start(flash_fail=1) == {"version": "1.0.0"}
    updatable.offer("1.1.0")
    updatable.device.expected_restarts += 1
    updatable.order("1.1.0")
    assert updatable.registered() == {"version": "1.1.0", "update": report("1.1.0", "trial", "-")}
    assert updatable.registered()["update"] == report("1.1.0", "installed", "-")
    # The order comes again, as the device couldn't note it: nothing is done twice.
    asked = len(updatable.pieces.asked)
    updatable.order("1.1.0")
    assert updatable.registered()["update"] == report("1.1.0", "installed")
    assert len(updatable.pieces.asked) == asked


def test_a_file_without_end_is_refused(updatable):
    updatable.start()
    data = updatable.offer("1.1.0")
    updatable.pieces.files["1.1.0", "B"] = data + bytes(400_000)
    updatable.order("1.1.0")
    refused(updatable, "1.1.0")


def test_a_download_given_up_while_away_is_registered_once(updatable, link, handler, journal):
    """The next registration says it failed, and is the only one."""
    updatable.start(fetch_limit=20)
    updatable.offer("1.1.0")
    updatable.pieces.spoil = lambda n, topic, data: []  # nobody answers
    updatable.order("1.1.0")
    logged(journal, "app.updating", updatable.mark, timeout=10)
    link.refuse_connections()
    link.drop_connections()
    logged(journal, "app.update", updatable.mark, timeout=40, result="failed")
    link.accept_connections()
    assert updatable.registered(timeout=60)["update"] == report("1.1.0", "failed")
    again = journal.wait(lambda r: r.type == "log.event" and r.attributes.get("event") == "conn.closed",
                         after=updatable.mark, timeout=5)  # fmt: skip
    assert again is None, "it connected again, to register the same"


def test_a_device_that_is_refused_or_not_answered_asks_for_nothing(updatable, device, handler, journal):
    updatable.start()
    updatable.offer("1.1.0")
    updatable.pieces.spoil = lambda n, topic, data: []  # nobody answers
    updatable.order("1.1.0")
    logged(journal, "app.updating", updatable.mark, timeout=10)
    journal.wait(lambda r: len(updatable.pieces.asked) == 2, after=updatable.mark, timeout=10)
    device.power_off()
    asked = len(updatable.pieces.asked)
    assert asked == 2  # it asked again, and no more than that
    # A power cut ends a download. A new order while refused never arrives.
    updatable.begin()
    registration = handler.registration(30)
    assert registration["app"]["update"] == report("1.1.0", "failed")
    handler.ack(registration["req"], "refused", "unknown")
    logged(journal, "app.registration_refused", updatable.mark, timeout=10)
    updatable.order("1.1.0", "u-43")
    logged(journal, "mqtt.gated", updatable.mark, timeout=10)
    assert len(updatable.pieces.asked) == asked


def test_a_second_order_waits_its_turn(updatable, journal):
    updatable.start()
    updatable.offer("1.1.0")
    updatable.offer("1.2.0")
    updatable.pieces.spoil = lambda n, topic, data: [(topic, data)] if n < 100 else []
    updatable.order("1.1.0")
    logged(journal, "app.updating", updatable.mark, timeout=10)
    updatable.order("1.2.0", "u-43")
    logged(journal, "app.update_not_taken", updatable.mark, timeout=10, order="u-43")
