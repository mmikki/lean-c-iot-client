"""The boot loader (firmware/bootloader, docs/api-design.md, section 40): which
of the two versions in flash starts, and that nothing else ever does. The
firmware is boot.c, which says which image it is and ends. It never
confirms itself, so a new version is always on trial."""

from __future__ import annotations

import random

import area
import pytest
from chip import COUNTER, PAGE, PLACE_SIZE, PLACES, ROW, Chip, counter_row, image
from conftest import FW, TAGS, Firmware, firmware
from cryptography.hazmat.primitives import serialization as ser
from cryptography.hazmat.primitives.asymmetric import ec

CUT_EXIT = 75  # flash_file.h, FLASH_FILE_CUT_EXIT
OTHER_MODEL = "00000000-0000-4000-8000-000000000001"

pytestmark = pytest.mark.needs("host-flash")


class Loader(Firmware):
    def __init__(self, dut, tmp_path):
        super().__init__(dut, "bootloader")
        self.chip, self.tmp_path = Chip(tmp_path / "chip.bin"), tmp_path

    def put(self, place: str, version: str, **options) -> None:
        self.chip.put(place, self.image(place, version, **options))

    def image(self, place: str, version: str, **options) -> bytes:
        return image(FW, self.tmp_path, "boot", place, version, **options)

    def power_on(self, cut: int = 0, worn: int = 0) -> None:
        self.flash_area(self.tmp_path / "settings.area", area.SETTINGS_MAGIC, area.SETTINGS_ADDR,
                        {TAGS["boot_cut"]: cut, TAGS["boot_worn"]: worn, TAGS["chip_file"]: str(self.chip.path)})  # fmt: skip
        self.start()

    def starts(self, place: str, version: str) -> None:
        """The power comes on, and this version runs, which says so itself."""
        self.power_on()
        self.wait_for_line(f"firmware: {place} {version}", timeout=10)
        self.wait_for_exit(timeout=10, code=0)

    def starts_nothing(self) -> None:
        """It doesn't give up either: it resets the board and looks again."""
        self.power_on()
        for _ in range(2):
            self.wait_for_line("boot: nothing to start", timeout=15)
        self.power_off()  # it listens to nobody


@pytest.fixture
def loader(dut, tmp_path) -> Loader:
    return Loader(dut, tmp_path)


def damaged(data: bytes, at: int = 0x1000) -> bytes:
    return data[:at] + bytes([data[at] ^ 1]) + data[at + 1 :]


@pytest.mark.parametrize("place", ["A", "B"])
def test_a_confirmed_version_starts_from_either_place_every_time(loader, place):
    loader.put(place, "1.2.3", confirm=True)
    for _ in range(2):
        loader.starts(place, "1.2.3")


@pytest.mark.parametrize("old,new", ["AB", "BA"])
def test_a_new_version_has_one_start_to_prove_itself(loader, old, new):
    """And not one byte of the old one has changed meanwhile."""
    loader.put(old, "1.0.0", confirm=True)
    loader.starts(old, "1.0.0")
    before = loader.chip.place(old)
    loader.put(new, "1.10.0")
    loader.starts(new, "1.10.0")
    assert loader.chip.place(old) == before
    loader.starts(old, "1.0.0")
    loader.starts(old, "1.0.0")
    assert loader.chip.place(old) == before
    assert loader.chip.place(new) == b"\xff" * PLACE_SIZE


def foreign_key(tmp_path):
    path = tmp_path / "foreign.pem"
    path.write_bytes(ec.generate_private_key(ec.SECP256R1()).private_bytes(
        ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()))  # fmt: skip
    return path


@pytest.mark.parametrize("fault", ["changed code", "changed version", "another key", "another model", "built for A",
                                   "older", "without its last row", "cut short"])  # fmt: skip
def test_what_may_not_start_does_not(loader, tmp_path, fault):
    """Each is marked as confirmed, which is no proof of anything."""
    loader.put("A", "1.1.0", confirm=True)
    new = {
        "changed code": lambda: damaged(loader.image("B", "1.2.0", confirm=True)),
        "changed version": lambda: damaged(loader.image("B", "1.0.0", confirm=True), 21),  # 1.0 to 1.1, or the like
        "another key": lambda: loader.image("B", "1.2.0", confirm=True, key=foreign_key(tmp_path)),
        "another model": lambda: loader.image("B", "1.2.0", confirm=True, model=OTHER_MODEL),
        "built for A": lambda: loader.image("B", "1.2.0", confirm=True, built_for="A"),
        "older": lambda: loader.image("B", "1.0.9", confirm=True),
        "without its last row": lambda: loader.image("B", "1.2.0", pad=False),
        "cut short": lambda: loader.image("B", "1.2.0", confirm=True)[:0x2000],
    }[fault]()
    loader.chip.put("B", new)
    loader.starts("A", "1.1.0")


def test_the_spare_key_signs_too(loader):
    loader.put("A", "1.0.0", confirm=True)
    loader.put("B", "1.1.0", confirm=True, key=FW / "keys/spare.pem")
    loader.starts("B", "1.1.0")


def test_the_old_version_is_the_rescue_from_a_damaged_one(loader):
    loader.put("A", "1.0.0", confirm=True)
    loader.put("B", "1.1.0", confirm=True)
    loader.starts("B", "1.1.0")
    loader.chip.put("B", damaged(loader.chip.place("B")))
    loader.starts("A", "1.0.0")


def test_after_a_security_fix_the_old_version_never_starts_again(loader):
    """The counter is raised once the new version is confirmed, not before."""
    loader.put("A", "1.0.0", confirm=True)
    loader.put("B", "1.1.0", counter=1)
    loader.starts("B", "1.1.0")  # on trial
    loader.starts("A", "1.0.0")
    loader.put("B", "1.1.0", counter=1, confirm=True)
    loader.starts("B", "1.1.0")
    loader.chip.put("B", damaged(loader.chip.place("B")))
    loader.starts_nothing()


@pytest.mark.parametrize("contents", ["erased", "random", "zeros"])
def test_it_never_starts_what_is_no_image_and_never_stops_trying(loader, contents):
    size = PLACE_SIZE
    for n, place in enumerate("AB"):
        loader.chip.put(place, {"erased": b"\xff" * size, "zeros": bytes(size),
                                "random": random.Random(n).randbytes(size)}[contents])  # fmt: skip
    loader.starts_nothing()


def test_a_trial_whose_note_can_not_be_written_is_over(loader):
    """The row looks blank and refuses all the same, as a worn one may."""
    loader.put("A", "1.0.0", confirm=True)
    loader.starts("A", "1.0.0")
    before = loader.chip.place("A")
    loader.put("B", "1.1.0")
    loader.power_on(worn=PLACES["B"] + PLACE_SIZE - 3 * ROW)
    loader.wait_for_line("boot: a trial without its note is over", timeout=10)
    loader.wait_for_line("firmware: A 1.0.0", timeout=10)
    loader.wait_for_exit(timeout=10, code=0)
    assert loader.chip.place("A") == before
    assert loader.chip.place("B") == b"\xff" * PLACE_SIZE


END = PLACES["B"] + PLACE_SIZE


@pytest.mark.parametrize("row,starts", [("header", "AA"), ("code", "AA"), ("signature", "AA"), ("copy_done", "BB"),
                                        ("image_ok", "BA"), ("magic", "AA"), ("counter", "BB")])  # fmt: skip
def test_a_row_that_can_not_be_read_stops_no_start(loader, row, starts):
    """It reads as zeros, as the chip's driver gives it (iotc_flash.h). The
    newer version starts if it is whole, and otherwise the old one. Without its
    confirmation it is on trial, and has one start."""
    new = loader.image("B", "1.1.0", confirm=True)
    code = int.from_bytes(new[8:10], "little") + int.from_bytes(new[12:16], "little")  # with its header
    loader.put("A", "1.0.0", confirm=True)
    loader.chip.put("B", new)
    at = {"header": PLACES["B"], "code": PLACES["B"] + 0x1000, "signature": PLACES["B"] + (code + 80) // ROW * ROW,
          "copy_done": END - 3 * ROW, "image_ok": END - 2 * ROW, "magic": END - ROW, "counter": COUNTER}[row]  # fmt: skip
    loader.chip.write(at, bytes(ROW))
    for place in starts:
        loader.starts(place, {"A": "1.0.0", "B": "1.1.0"}[place])


@pytest.mark.parametrize("why", ["a row refuses", "every row refuses", "the page is full"])
def test_a_counter_that_can_not_be_raised_stops_no_start(loader, why):
    """The version is confirmed and whole: MCUboot alone would start nothing."""
    loader.put("A", "1.0.0", confirm=True, counter=1)
    loader.put("B", "1.1.0", confirm=True, counter=2)
    loader.chip.write(COUNTER, counter_row(1) * (PAGE // ROW if why == "the page is full" else 1))
    before = loader.chip.read(COUNTER, PAGE)
    for _ in range(2):
        loader.power_on(worn={"a row refuses": COUNTER + ROW, "every row refuses": 1}.get(why, 0))
        if why != "a row refuses":
            loader.wait_for_line("boot: the counter can't be raised, so it stays", timeout=10)
        loader.wait_for_line("firmware: B 1.1.0", timeout=10)
        loader.wait_for_exit(timeout=10, code=0)
    if why == "a row refuses":  # the next one has it, once
        assert loader.chip.read(COUNTER + 2 * ROW, 2 * ROW) == counter_row(2) + b"\xff" * ROW
        loader.chip.put("B", damaged(loader.chip.place("B")))
        loader.starts_nothing()
    else:
        assert loader.chip.read(COUNTER, PAGE) == before


def test_flash_that_refuses_every_write_still_starts_a_version(loader):
    loader.put("A", "1.0.0", confirm=True)
    loader.put("B", "1.1.0")
    for _ in range(2):
        loader.power_on(worn=1)
        loader.wait_for_line("firmware: B 1.1.0", timeout=10)
        loader.wait_for_exit(timeout=10, code=0)


def test_a_power_cut_at_any_write_of_the_boot_loader(loader):
    """Three starts write: a trial's, the one that goes back, and the one that
    raises the counter. Whatever a cut leaves, the next start is of a whole
    version, and never of one that may not start."""
    old = loader.image("A", "1.0.0", confirm=True)
    trial = loader.image("B", "1.1.0", counter=1)
    confirmed = loader.image("B", "1.1.0", counter=1, confirm=True)
    over = b""  # the trial's, once it has had its start

    def start(b: bytes, cut: int, comes: bool = True) -> None:
        """A start that a cut ends at that write, or no longer comes to it."""
        loader.chip.write(0, b"\xff" * (1024 * 1024))
        loader.chip.put("A", old)
        loader.chip.put("B", b)
        loader.power_on(cut)
        if not comes:
            loader.wait_for_line("firmware: B 1.1.0" if b != over else "firmware: A 1.0.0", timeout=10)
        loader.wait_for_exit(timeout=10, code=CUT_EXIT if comes else 0)

    def next_start() -> str:
        loader.power_on()
        line = loader.wait_for_line("firmware: ", timeout=10).attributes["line"]
        loader.wait_for_exit(timeout=10, code=0)
        return line

    # The note of the trial's first start is one write. The row can't be
    # written again, so a trial that a cut left without its note must end
    # there: MCUboot alone would start it every time, with no way back.
    start(trial, 1)
    assert next_start() == "firmware: A 1.0.0"
    assert next_start() == "firmware: A 1.0.0"
    start(trial, 2, comes=False)

    # A confirmed version has the same note, without a meaning, and then the
    # counter's raise.
    start(confirmed, 1)
    assert next_start() == "firmware: B 1.1.0"
    start(confirmed, 2)
    assert next_start() == "firmware: B 1.1.0"
    assert loader.chip.read(COUNTER, ROW) == bytes(ROW)  # the row the cut spoiled
    assert loader.chip.read(COUNTER + ROW, 4) == b"\x01\0\0\0"  # raised in the next
    start(confirmed, 3, comes=False)

    # Going back: the image on trial is erased, page by page, and then the
    # old one gets its note, as this is its first start on this chip.
    start(trial, 0, comes=False)
    over = loader.chip.place("B")
    pages = PLACE_SIZE // PAGE
    for cut in (1, 2, pages // 2, pages, pages + 1):
        start(over, cut)
        assert next_start() == "firmware: A 1.0.0"
    start(over, pages + 2, comes=False)


@pytest.mark.parametrize("place", ["A", "B"])
def test_the_reference_firmware_runs_from_either_place(place, device, handler, tmp_path):
    chip = Chip(tmp_path / "chip.bin")
    chip.put(place, image(FW, tmp_path, "iotc_ref", place, "1.0.0", confirm=True))
    device.dut.flash(firmware("bootloader"))
    device.start(register=1, reg_ack_timeout=30000, flash_file=str(tmp_path / "flash.bin"), chip_file=str(chip.path))
    device.wait_for_line(f"boot: {place} 1.0.0", timeout=10)
    handler.ack(handler.registration(timeout=30)["req"])
    device.wait_for_log("app.registered", timeout=10)
