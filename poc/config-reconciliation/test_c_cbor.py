"""The C spike's checker (c/recon_cbor.c) against Python's (dcbor.py):
it accepts what Python's accepts, and nothing else, by the known cases
and by random bytes."""

import ctypes
import random

import pytest

import dcbor
from cdevice import library
from recon import Limits
from test_dcbor import VALUES

LIB = library(Limits())
LIB.recon_cbor_check.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
LIB.recon_cbor_check.restype = ctypes.c_bool


def c_accepts(wire: bytes) -> bool:
    return LIB.recon_cbor_check(wire, len(wire))


def python_accepts(wire: bytes) -> bool:
    try:
        dcbor.decode(wire)
        return True
    except dcbor.NotDeterministic:
        return False


@pytest.mark.parametrize("value", VALUES, ids=repr)
def test_what_python_writes_c_accepts(value):
    assert c_accepts(dcbor.encode(value))


@pytest.mark.parametrize("wire", [
    b"\x18\x05", b"\x19\x00\xff", b"\x78\x01a", b"\xa2\x61b\x00\x61a\x00", b"\xa2\x61a\x00\x61a\x01",
    b"\xf9\x3c\x00", b"\xfb" + b"\x3f\xf0" + b"\x00" * 6, b"\xc0\x60", b"\x9f\xff", b"\x00\x00", b"\x62\xc3",
    b"\x61\xff", b"\x62\xc0\x80", b"\x63\xed\xa0\x80", b"\xa1\x80\x00", b"\x81" * 10 + b"\x00", b"",
], ids=lambda w: w.hex() or "nothing")
def test_what_python_refuses_c_refuses(wire):
    assert not python_accepts(wire)
    assert not c_accepts(wire)


def test_random_bytes_are_judged_alike():
    rng = random.Random(1)
    accepted = 0
    for _ in range(100_000):
        n = rng.randint(1, 12)
        wire = bytes(rng.choice([rng.randrange(256), 0x18, 0x19, 0x61, 0x62, 0x81, 0x82, 0xa1, 0xa2, 0xf5, 0xc3])
                     for _ in range(n))
        assert c_accepts(wire) == python_accepts(wire), wire.hex()
        accepted += c_accepts(wire)
    assert accepted > 1000   # the random bytes reached valid items too


def test_mutations_of_real_messages_are_judged_alike():
    rng = random.Random(2)
    base = [dcbor.encode(v) for v in VALUES if isinstance(v, (dict, list))] + [dcbor.encode(
        {"v": 1, "seq": 41, "full": True, "domains": {"debug": {"e": 0, "n": 2, "schema": 1, "content": b"\1" * 16}}})]
    for _ in range(50_000):
        wire = bytearray(rng.choice(base))
        for _ in range(rng.randint(1, 3)):
            if wire and rng.random() < 0.7:
                wire[rng.randrange(len(wire))] = rng.randrange(256)
            elif wire:
                del wire[rng.randrange(len(wire))]
        assert c_accepts(bytes(wire)) == python_accepts(bytes(wire)), bytes(wire).hex()
