"""The flash of a microcontroller with a boot loader, as a file for QEMU
(boards/mps2-an386/chip_flash.h), and the images to put in it, signed by
MCUboot's imgtool (docs/api-design.md, section 40)."""

from __future__ import annotations

import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).parents[2]
IMGTOOL = ROOT / "third_party/mcuboot/scripts/imgtool.py"

SIZE, PAGE, ROW = 1024 * 1024, 8192, 16
PLACES = {"A": 0x10000, "B": 0xA0000}
PLACE_SIZE = 0x50000
COUNTER = 0xE000  # in what is hidden from the firmware


def counter_row(value: int) -> bytes:
    """A raise to value (firmware/bootloader/counter.c)."""
    return struct.pack("<4I", value, value ^ 0xFFFFFFFF, value, value ^ 0xFFFFFFFF)


def image(fw: Path, tmp_path: Path, name: str, place: str, version: str, *, key: Path | None = None, counter: int = 0,
          model: str | None = None, built_for: str | None = None, pad: bool = True, confirm: bool = False,
          first: bytes | None = None) -> bytes:  # fmt: skip
    """The firmware `name` for `place`, signed as `version`. With pad, it has the
    trailer that makes MCUboot consider it, as the device writes after a
    download, and with confirm it is no trial, as a factory leaves it. first: the
    instructions it starts with instead of its own, for one that doesn't work."""
    built_for = built_for or place
    out = tmp_path / f"{name}-{place}-{version}.signed"
    command = [sys.executable, str(IMGTOOL), "sign", "--key", str(key or fw / "keys/release.pem"),
               "--align", str(ROW), "--max-align", str(ROW), "--version", version, "--header-size", "0x400",
               "--pad-header", "--slot-size", hex(PLACE_SIZE), "--security-counter", str(counter),
               "--rom-fixed", hex(PLACES[built_for]), "--cid", model or (fw / "keys/model").read_text()]  # fmt: skip
    if pad:
        command.append("--pad")
    if confirm:
        command.append("--confirm")
    code = fw / f"{name}_{built_for.lower()}.bin"
    if first is not None:
        data = bytearray(code.read_bytes())
        reset = int.from_bytes(data[4:8], "little") - 1 - PLACES[built_for] - 0x400
        data[reset : reset + len(first)] = first
        code = out.with_suffix(".code")
        code.write_bytes(data)
    done = subprocess.run([*command, str(code), str(out)],
                          capture_output=True, text=True, timeout=60, check=False)  # fmt: skip
    assert done.returncode == 0, done.stdout + done.stderr
    return out.read_bytes()


class Chip:
    """The chip's 1 MB, in a file that outlives a power cut."""

    def __init__(self, path: Path):
        self.path = path
        path.write_bytes(b"\xff" * SIZE)

    def read(self, at: int, length: int) -> bytes:
        return self.path.read_bytes()[at : at + length]

    def write(self, at: int, data: bytes) -> None:
        with self.path.open("r+b") as f:
            f.seek(at)
            f.write(data)

    def place(self, place: str) -> bytes:
        return self.read(PLACES[place], PLACE_SIZE)

    def put(self, place: str, data: bytes) -> None:
        assert len(data) <= PLACE_SIZE
        self.write(PLACES[place], data.ljust(PLACE_SIZE, b"\xff"))
