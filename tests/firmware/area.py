"""The areas a firmware test has QEMU load before the firmware starts
(firmware/area.h): four bytes of magic, then items, each a tag and a
length (16 bits, little-endian) and the value; tag 0 ends it.
"""

from __future__ import annotations

import struct
from pathlib import Path

SETTINGS_MAGIC, TOKEN_MAGIC = b"IOTS", b"IOTK"
SETTINGS_ADDR, TOKEN_ADDR = 0x20300000, 0x20380000  # boards/mps2-an386/mps2-an386.ld
SIZE = 512 * 1024

SEED = 1  # TEST ONLY: test_entropy.c's seed
FIRST_OWN = 16


def encode(magic: bytes, items: dict[int, bytes | str | int]) -> bytes:
    out = bytearray(magic)
    for tag, value in items.items():
        if isinstance(value, str):
            value = value.encode()
        elif isinstance(value, int):
            value = struct.pack("<I", value)
        out += struct.pack("<HH", tag, len(value)) + value
    out += struct.pack("<HH", 0, 0)
    if len(out) > SIZE:
        raise ValueError(f"the area holds {SIZE} bytes, not {len(out)}")
    return bytes(out)


def loader(path: Path, magic: bytes, address: int, items: dict[int, bytes | str | int]) -> list[str]:
    """Write the area to path; returns QEMU's options to load it."""
    path.write_bytes(encode(magic, items))
    return ["-device", f"loader,file={path},addr={address:#x},force-raw=on"]
