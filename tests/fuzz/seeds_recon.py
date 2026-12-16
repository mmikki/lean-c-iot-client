#!/usr/bin/env python3
"""Seeds for fuzz_recon: a cloud's and a technician's side of a few
sessions, in the fuzz target's input format, { op, len[2], payload }...
(fuzz_recon.c).

    python3 -I tests/fuzz/seeds_recon.py tests/fuzz/corpus/fuzz_recon
"""
import hashlib
import pathlib
import struct
import sys

STATE_ACK, AUDIT_ACK, CHANGE, FETCH, OTHER, EDIT, CONNECT, DISCONNECT, RESEND, RESTART, STORAGE, SENDS = range(12)
LIFE = 0x5A5A5A5A          # the fuzz target's random bytes
FIRST_REPORT = 65537       # block 1, count 1


def head(major, n):
    if n < 24:
        return bytes([major << 5 | n])
    for ai, size in ((24, 1), (25, 2), (26, 4), (27, 8)):
        if n < 1 << (8 * size):
            return bytes([major << 5 | ai]) + n.to_bytes(size, "big")
    raise ValueError(n)


def cbor(v):
    """Deterministic CBOR: shortest heads, map keys in the bytewise order of their encodings."""
    if isinstance(v, bool):
        return b"\xf5" if v else b"\xf4"
    if isinstance(v, int):
        return head(0, v)
    if isinstance(v, bytes):
        return head(2, len(v)) + v
    if isinstance(v, str):
        b = v.encode()
        return head(3, len(b)) + b
    if isinstance(v, list):
        return head(4, len(v)) + b"".join(cbor(x) for x in v)
    if isinstance(v, dict):
        pairs = sorted((cbor(k), cbor(x)) for k, x in v.items())
        return head(5, len(pairs)) + b"".join(k + x for k, x in pairs)
    raise TypeError(v)


def h(content):
    return hashlib.sha256(content).digest()[:16]


def op(kind, payload=b""):
    return struct.pack(">BH", kind, len(payload)) + payload


ALPHA = cbor({"level": 3})     # the fuzz target's factory content


def ack(seq):
    return cbor({"v": 1, "seq": seq, "life": LIFE})


def change(n, domain="alpha", expect=(0, 0), schema=1, content=None, rebase=None):
    m = {"n": n, "v": 1, "domain": domain, "expect": list(expect), "schema": schema}
    if content is not None:
        m["content"] = content
    if rebase is not None:
        m["rebase"] = rebase
    return cbor(m)


def edit(domain, now, licence, content):
    return bytes([domain, now, len(licence)]) + licence + content


ONLINE = op(CONNECT) + op(STATE_ACK, ack(FIRST_REPORT))

SEEDS = {
    "online": ONLINE,
    "change": ONLINE + op(CHANGE, change(1, content=cbor({"level": 4}))) + op(CONNECT),
    "change_then_ack": ONLINE + op(CHANGE, change(1, content=cbor({"level": 4}))) + op(RESEND)
    + op(STATE_ACK, ack(FIRST_REPORT + 1)),
    "change_invalid": ONLINE + op(CHANGE, change(1, domain="beta", schema=2, content=cbor({"a": 1}))) + op(RESEND),
    "change_other_schema": ONLINE + op(CHANGE, change(1, schema=2, content=cbor({}))),
    "change_stale": ONLINE + op(CHANGE, change(1, expect=(5, 0), content=cbor({"level": 4}))),
    "change_not_cbor": ONLINE + op(CHANGE, change(1, content=b"\xa1\x61")),
    "rebase": ONLINE + op(CHANGE, change(1, rebase=h(ALPHA))) + op(RESEND),
    "off": ONLINE + op(CHANGE, change(1)) + op(RESEND),
    "fetch": ONLINE + op(FETCH, cbor({"v": 1, "hash": h(ALPHA), "domain": "alpha"})) + op(RESEND),
    "edit": op(CONNECT) + op(EDIT, edit(0, 10, b"\x00L-1", cbor({"level": 5}))) + op(RESEND)
    + op(AUDIT_ACK, ack(0)) + op(AUDIT_ACK, ack(1)),
    "edit_refused": op(EDIT, edit(0, 10, b"\x03L-1", cbor({"level": 5}))),
    "edit_long_id": op(EDIT, edit(0, 10, b"\x00" + b"L" * 40, cbor({"level": 5}))),
    # Found by the fuzzer before 0.2.0: an ID that isn't UTF-8 made an audit the cloud refuses.
    "edit_id_not_text": op(EDIT, edit(0, 10, b"\x00L-\xe2", cbor({"level": 5}))) + op(RESTART) + op(CONNECT),
    "edit_then_change": ONLINE + op(EDIT, edit(0, 10, b"\x00L-1", cbor({"level": 5})))
    + op(CHANGE, change(1, expect=(0, 1), content=cbor({"level": 6}))) + op(RESEND),
    "restart": op(EDIT, edit(0, 10, b"\x00L-1", cbor({"level": 5}))) + op(RESTART) + ONLINE,
    "storage_fails": op(STORAGE, b"\x02") + op(EDIT, edit(0, 10, b"\x00L-1", cbor({"level": 5}))) + op(RESTART),
    "sends_fail": op(SENDS, b"\x01") + op(CONNECT) + op(SENDS, b"\x00") + op(RESEND) + op(DISCONNECT),
    "other_type": op(CONNECT) + op(OTHER, b"\x00" + ack(FIRST_REPORT)) + op(OTHER, b"\x04" + ack(1)),
    "licence": op(EDIT, edit(1, 10, cbor({"sig": bytes(64), "body": cbor({
        "id": "L-1", "device": "SN-0001", "domains": ["beta"], "not_after": 100})}), cbor({}))),
}


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SEEDS.items():
        (out / name).write_bytes(data)


if __name__ == "__main__":
    main()
