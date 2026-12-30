#!/usr/bin/env python3
"""Seeds for fuzz_ref: what the reference applications read, each after the
byte that says which of them reads it (fuzz_ref.c).

    python3 -I tests/fuzz/seeds_ref.py tests/fuzz/corpus/fuzz_ref
"""
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "poc/config-reconciliation"))
import dcbor  # noqa: E402  the PoC's deterministic CBOR

ORDER, ORDER_UPDATES, COMMAND, PIECE, MONITOR, REQUEST, RECORD, TEXT, STORED = range(9)
SITE = ord("G")
ORDERS = ord("O")
BOOT = "6a1c8a52-6f0e-4b8f-9d5e-0c7a4f0f9a11"
TOPIC = "c2d/SX100-000300/fw/1.3.0/B/"


def piece(at, length, topic=None):
    return struct.pack(">HH", at, length) + (topic or TOPIC + str(at)).encode()


def grub(*lines):
    text = "\n".join(["# GRUB Environment Block", *lines, ""]).encode()
    return text + b"#" * (1024 - len(text))


SEEDS = {
    "order-restart": (ORDER, {"op": "restart", "id": "r-17"}),
    "order-again": (ORDER, {"op": "restart", "id": "last"}),
    "order-update": (ORDER_UPDATES, {"op": "update", "id": "u-42", "version": "1.3.0"}),
    "order-update-off": (ORDER, {"op": "update", "id": "u-42", "version": "1.3.0"}),
    "order-unknown": (ORDER, {"op": "erase", "id": "e-1"}),
    "order-long-id": (ORDER, {"op": "restart", "id": "x" * 33}),
    "command-ping": (COMMAND, {"do": "ping", "id": 7}),
    "command-ping-name": (COMMAND, {"do": "ping", "id": "a-1:b_2.c"}),
    "command-led": (COMMAND, {"do": "led", "id": 8, "on": True}),
    "command-led-off": (COMMAND, {"do": "led", "id": "c-9", "on": False}),
    "command-no-id": (COMMAND, {"do": "led", "on": True}),
    "orders-none": (ORDERS, b"\x01\x00\x00"),
    "orders-some": (ORDERS, b"\x01\x01\x02 r-17 u-42 r-16"),
    "orders-used-up": (ORDERS, b"\x01\x03\x03 a b c d"),
    "piece-first": (PIECE, piece(0, 512)),
    "piece-last": (PIECE, piece(512, 100)),
    "piece-no-file": (PIECE, piece(0, 0)),
    "piece-no-room": (PIECE, piece(39900, 512)),
    "piece-other": (PIECE, piece(0, 512, TOPIC + "512")),
    "check-answer": (MONITOR, {"id": "5f3a90c1"}),
    "monitor-record": (MONITOR, "2 777600\n"),
    "monitor-most": (MONITOR, "4294967295 4294967295\n"),
    "request-status": (REQUEST, "status"),
    "request-works": (REQUEST, "works"),
    "request-install": (REQUEST, "install u-42 1.3.0"),
    "request-path": (REQUEST, "install u-42 ../1.3.0"),
    "request-slash-id": (REQUEST, "install u/42 1.3.0"),
    "request-slash-version": (REQUEST, "install u-42 1.3/0"),
    "record-none": (RECORD, "none"),
    "record-installing": (RECORD, f"installing u-42 1.3.0 B 0 {BOOT}"),
    "record-restart": (RECORD, f"restart u-42 1.3.0 B 0 {BOOT}"),
    "record-trial": (RECORD, f"trial u-42 1.3.0 B 1 {BOOT}"),
    "text-conf": (TEXT, "# the update\n[other]\nversion=9\n[update]\nurl=https://u/\nversion=1.0.0\n"),
    "text-version": (TEXT, "1.10.0-rc1"),
    "text-refused": (TEXT, "LastError: signature verification failed: x\n"),
    "stored-order": (STORED, b"\x01\x01r-17"),
    "stored-said": (STORED, b"\x01\x00r-17"),
    "stored-grub-a": (STORED, grub("ORDER=A B", "A_OK=1", "A_TRY=0", "B_OK=0", "B_TRY=0")),
    "stored-grub-b": (STORED, grub("ORDER=B A", "A_OK=1", "A_TRY=0", "B_OK=1", "B_TRY=1")),
    "site-none": (SITE, dcbor.encode({})),
    "site-list": (SITE, dcbor.encode({"site": "site-12", "gateways": {"GW-0001": {}, "GW-0002": {}},
                                      "devices": {"SN-0001": {"released": True}, "SN-0042": {}}})),
    "site-other": (SITE, dcbor.encode({"site": "site-13", "gateways": {"GW-0003": {}}, "devices": {}})),
    "site-readings": (SITE, dcbor.encode({"topics": {"+/telemetry": {"wait_ms": 600000, "live_ms": 250},
                                                     "GW-0001/plant/#": {"wait_ms": 60000}}, "live_until": 1798632000})),
    "site-overlap": (SITE, dcbor.encode({"topics": {"+/a/+": {"wait_ms": 1}, "+/a/#": {"wait_ms": 1}}})),
    "site-own-batch": (SITE, dcbor.encode({"topics": {"+/#": {"wait_ms": 1}}})),
}


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, (kind, what) in SEEDS.items():
        if isinstance(what, dict):
            what = json.dumps(what, separators=(",", ":"))
        if isinstance(what, str):
            what = what.encode()
        (out / name).write_bytes(bytes([kind]) + what)


if __name__ == "__main__":
    main()
