#!/usr/bin/env python3
"""Seeds for fuzz_recon: a cloud's and a technician's side of a few
sessions, in the fuzz target's input format, { op, len[2], payload }...
(fuzz_recon.c); and for fuzz_licence, licences (fuzz_licence.c).

    python3 -I tests/fuzz/seeds_recon.py tests/fuzz/corpus
"""
import hashlib
import pathlib
import struct
import sys

STATE_ACK, AUDIT_ACK, CHANGE, FETCH, OTHER, EDIT, CONNECT, DISCONNECT, RESEND, RESTART, STORAGE, SENDS, DAMAGE, FLIP = range(14)
COUNTS, FIRST_DOMAIN, FIRST_EVENT = 0, 1, 17   # record numbers: RECON_ID_* with the default limits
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
    # Storage damaged, then read at a restart.
    "damaged_counters": op(DAMAGE, bytes([COUNTS]) + b"\xff" * 8) + op(RESTART) + ONLINE,
    "erased_counters": op(DAMAGE, bytes([COUNTS])) + op(RESTART) + ONLINE,
    "damaged_domain": op(DAMAGE, bytes([FIRST_DOMAIN]) + bytes(40)) + op(RESTART) + op(CONNECT),
    "erased_domain": op(DAMAGE, bytes([FIRST_DOMAIN + 1])) + op(RESTART) + op(CONNECT),
    "damaged_event": op(EDIT, edit(0, 10, b"\x00L-1", cbor({"level": 5}))) + op(DAMAGE, bytes([FIRST_EVENT, 1, 2]))
    + op(RESTART) + op(CONNECT),
    "flipped_domain_len": op(FLIP, bytes([FIRST_DOMAIN, 0, 4, 0x01])) + op(RESTART) + op(CONNECT),
    "flipped_domain_hash": op(FLIP, bytes([FIRST_DOMAIN, 0, 40, 0x80])) + op(RESTART) + op(CONNECT),
    "flipped_content": op(FLIP, bytes([FIRST_DOMAIN, 0, 0xA0, 0x01])) + op(RESTART) + op(CONNECT)
    + op(FETCH, cbor({"v": 1, "hash": h(ALPHA), "domain": "alpha"})) + op(RESEND),
    "flipped_counters": op(FLIP, bytes([COUNTS, 0, 8, 0x10])) + op(RESTART) + ONLINE,
    "flipped_event": op(EDIT, edit(0, 10, b"\x00L-1", cbor({"level": 5}))) + op(FLIP, bytes([FIRST_EVENT, 0, 12, 0x04]))
    + op(RESTART) + op(CONNECT),
    "other_type": op(CONNECT) + op(OTHER, b"\x00" + ack(FIRST_REPORT)) + op(OTHER, b"\x04" + ack(1)),
}


def licence(sig=bytes(64), **body):
    fields = {"id": "L-1", "device": "SN-0001", "domains": ["display"], "not_after": 100}
    fields.update(body)
    return cbor({"sig": sig, "body": cbor({k: v for k, v in fields.items() if v is not None})})


# The example verifier's input: well formed, then each part wrong. None is
# signed by the fuzzer's key, which no one has.
LICENCES = {
    "unsigned": licence(),
    "other_device": licence(device="SN-0002"),
    "other_domains": licence(domains=["fwd", "debug"]),
    "no_id": licence(id=None),
    "short_sig": licence(sig=bytes(63)),
    "text_body": cbor({"sig": bytes(64), "body": "{}"}),
    "no_sig": cbor({"body": cbor({})}),
    "not_cbor": b"\xa2\x63sig",
}


def main():
    root = pathlib.Path(sys.argv[1])
    for target, seeds in (("fuzz_recon", SEEDS), ("fuzz_licence", LICENCES)):
        out = root / target
        out.mkdir(parents=True, exist_ok=True)
        for name, data in seeds.items():
            (out / name).write_bytes(data)


if __name__ == "__main__":
    main()
