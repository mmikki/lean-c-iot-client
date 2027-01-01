#!/usr/bin/env python3
"""Seeds for fuzz_drop: messages too large for the client, which it drops and
acknowledges (fuzz_drop.c).

    python3 -I tests/fuzz/seeds_drop.py tests/fuzz/corpus/fuzz_drop
"""
import pathlib
import sys

QOS0, QOS1, QOS1_AGAIN, QOS2, QOS3 = 0x00, 0x02, 0x0A, 0x04, 0x06


def packet(flags=QOS1, pieces=0, more=100, start=b"\x00\x07c2d/big\x12\x34"):
    return bytes([flags, pieces]) + more.to_bytes(2, "big") + bytes([len(start)]) + start


SEEDS = {
    "qos0": packet(QOS0),
    "qos1": packet(),
    "again_and_retained": packet(QOS1_AGAIN | 1),
    "qos2": packet(QOS2),
    "qos3": packet(QOS3),
    "byte_by_byte": packet(pieces=1),
    "in_pieces": packet(pieces=7),
    "three": packet() + packet(QOS0, 100) + packet(pieces=13, more=0),
    "no_id": packet(start=b"\x00\x07c2d/big\x00\x00"),
    "no_topic": packet(start=b"\x00\x00\x12\x34"),
    "topic_over_the_buffer": packet(more=1000, start=b"\x07\x00c2d/"),
    "id_at_the_end": packet(more=0, start=b"\x03\xfcc2d/"),
    "id_cut": packet(more=0, start=b"\x03\xfdc2d/"),
    "topic_past_the_end": packet(pieces=50, start=b"\xff\xf0c2d/"),
}

if __name__ == "__main__":
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SEEDS.items():
        (out / name).write_bytes(data)
