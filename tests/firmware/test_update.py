"""A signed update of the firmware over MQTT (docs/api-design.md, section 40;
maintenance-guide.md, section 9): the order, the download, the check and the
report. The boot loader's own tests are test_bootloader.py's."""

from __future__ import annotations

import ssl
import time

import pytest
from chip import PLACE_SIZE, Chip, image
from conftest import FW, firmware
from cryptography.hazmat.primitives import serialization as ser
from cryptography.hazmat.primitives.asymmetric import ec
from pieces import Pieces
from system_conftest import MAINT, logged

OTHER = {"A": "B", "B": "A"}


def order(version: str, id: str = "u-42") -> dict:
    return {"op": "update", "id": id, "version": version}


def report(version: str, result: str, id: str = "u-42") -> dict:
    return {"id": id, "version": version, "result": result}


@pytest.fixture
def pieces(broker, server_ca):
    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
    server_ca.configure_trust(context)
    context.check_hostname = False
    server_ca.issue_cert("cloud", common_name="cloud").configure_cert(context)
    with Pieces(broker.port, context) as service:
        yield service


class Updatable:
    """A device as it left the factory, with 1.0.0 in place A."""

    def __init__(self, device, handler, cloud, journal, tmp_path, pieces, place="A"):
        self.device, self.handler, self.cloud, self.journal = device, handler, cloud, journal
        self.tmp_path, self.pieces, self.runs = tmp_path, pieces, place
        self.chip = Chip(tmp_path / "chip.bin")
        self.chip.put(place, self.signed("1.0.0", place, confirm=True))
        device.dut.flash(firmware("bootloader"))

    def signed(self, version: str, place: str, **options) -> bytes:
        return image(FW, self.tmp_path, "iotc_ref", place, version, **options)

    def offer(self, version: str, **options) -> bytes:
        """The cloud has this release for the place that doesn't run."""
        place = OTHER[self.runs]
        self.pieces.files[(version, place)] = data = self.signed(version, place, pad=False, **options)
        return data

    def begin(self, **settings) -> None:
        self.mark = self.journal.last_seq
        self.device.start(register=1, reg_ack_timeout=30000, flash_file=str(self.tmp_path / "flash.bin"),
                          chip_file=str(self.chip.path), **settings)  # fmt: skip

    def start(self, result: str = "stored", **settings) -> dict:
        self.begin(**settings)
        return self.registered(result)

    def registered(self, result: str = "stored", timeout: float = 30) -> dict:
        """The next registration, answered, with maintenance subscribed."""
        registration = self.handler.registration(timeout)
        self.handler.ack(registration["req"], result, None if result == "stored" else "withdrawn")
        done = "app.registered" if result == "stored" else "app.registration_held"
        self.mark = logged(self.journal, done, self.mark, timeout=10).seq
        return registration["app"]

    def order(self, version: str, id: str = "u-42") -> None:
        self.cloud.publish(MAINT, order(version, id), qos=1)

    def update(self, version: str, result: str = "stored", id: str = "u-42") -> None:
        """Order it, and see it through its trial."""
        self.device.expected_restarts += 1
        self.order(version, id)
        assert self.registered(result) == {"version": version, "last_order": id,
                                           "update": report(version, "trial", id)}  # fmt: skip
        assert self.registered(result)["update"] == report(version, "installed", id)
        self.runs = OTHER[self.runs]


@pytest.fixture
def updatable(device, handler, cloud, journal, tmp_path, pieces, link) -> Updatable:
    return Updatable(device, handler, cloud, journal, tmp_path, pieces)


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


def foreign_key(tmp_path):
    path = tmp_path / "foreign.pem"
    path.write_bytes(ec.generate_private_key(ec.SECP256R1()).private_bytes(
        ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()))  # fmt: skip
    return path


def refused(updatable, version: str, result: str = "refused", id: str = "u-42") -> None:
    """Reported, without a restart, and the old one untouched."""
    assert updatable.registered()["update"] == report(version, result, id)
    assert updatable.device.running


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
        if n % 16 != 0:  # a burst can cost the emulated network a second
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
