#!/usr/bin/env python3
"""Seeds for fuzz_connack: a byte that chooses the session (bit 0, clean)
and the will (bit 1), then a CONNACK (fuzz_connack.c).

    python3 -I tests/fuzz/seeds_connack.py tests/fuzz/corpus/fuzz_connack
"""
import pathlib
import sys


def connack(props=b"", present=0, reason=0):
    body = bytes([present, reason, len(props)]) + props
    return bytes([0x20, len(body)]) + body


def text(identifier, value):
    return bytes([identifier, 0, len(value)]) + value


PROPERTIES = {
    "session_expiry": b"\x11\x00\x00\x0e\x10",
    "receive_max": b"\x21\x00\x01",
    "max_qos": b"\x24\x00",
    "no_retain": b"\x25\x00",
    "max_packet": b"\x27\x00\x00\x00\x01",
    "client_id": text(0x12, b"abc"),
    "topic_alias": b"\x22\x00\x05",
    "reason": text(0x1F, b"busy"),
    "user": b"\x26\x00\x01a\x00\x01b",
    "no_wildcards": b"\x28\x00",
    "no_sub_ids": b"\x29\x00",
    "no_shared": b"\x2a\x00",
    "keep_alive": b"\x13\x00\x1e",
    "response": text(0x1A, b"r/"),
    "server": text(0x1C, b"other"),
    "auth_method": text(0x15, b"m"),
    "auth_data": text(0x16, b"d"),
}
SEEDS = {name: b"\x00" + connack(p) for name, p in PROPERTIES.items()}
SEEDS |= {
    "clean": b"\x01" + connack(),
    "clean_but_present": b"\x01" + connack(present=1),
    "resumed": b"\x00" + connack(present=1),
    "will": b"\x02" + connack(),
    "refused": b"\x00" + connack(reason=0x87),
    "refused_present": b"\x00" + connack(present=1, reason=0x87),
    "twice": b"\x00" + connack(PROPERTIES["max_qos"] * 2),
    "all": b"\x00" + connack(b"".join(PROPERTIES.values())),
    "long_length": b"\x00\x20\x83\x00\x00\x00\x00",
    "length_past_the_end": b"\x00\x20\x86\x00\x00\x82\x01\x26\x00\x7d",
    "disconnect": b"\x00\xe0\x02\x87\x00",
}

if __name__ == "__main__":
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SEEDS.items():
        (out / name).write_bytes(data)
