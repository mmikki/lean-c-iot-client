"""Question 4: deterministic content, and the device's checker."""

import pytest

import dcbor
from dcbor import NotDeterministic

VALUES = [0, 23, 24, 255, 256, 65535, 65536, 2**32, -1, -24, -25, -2**32, "", "ä", b"", b"\x00" * 30,
          [], [1, [2, [3]]], {}, {"b": 1, "a": 2, "aa": 3}, {"rules": [{"qos": 1, "name": "x"}]}, True, False, None]


@pytest.mark.parametrize("value", VALUES, ids=repr)
def test_what_is_encoded_decodes_as_it_was(value):
    assert dcbor.decode(dcbor.encode(value)) == value


def test_the_same_configuration_gives_the_same_bytes_whatever_its_key_order():
    a = {"enabled": True, "interval_s": 60, "batch": 4}
    b = {"batch": 4, "interval_s": 60, "enabled": True}
    assert dcbor.encode(a) == dcbor.encode(b)


def test_map_keys_are_in_the_bytewise_order_of_their_encodings():
    # Shorter text keys first, since the head holds the length; then by bytes.
    assert list(dcbor.decode(dcbor.encode({"bb": 0, "c": 0, "ab": 0}))) == ["c", "ab", "bb"]


@pytest.mark.parametrize("wire, why", [
    (b"\x18\x05", "an integer not in its shortest form"),
    (b"\x19\x00\xff", "an integer not in its shortest form"),
    (b"\x78\x01a", "a length not in its shortest form"),
    (b"\xa2\x61b\x00\x61a\x00", "keys out of order"),
    (b"\xa2\x61a\x00\x61a\x01", "a repeated key"),
    (b"\xf9\x3c\x00", "a float"),
    (b"\xfb" + b"\x3f\xf0" + b"\x00" * 6, "a float"),
    (b"\xc0\x60", "a tag"),
    (b"\x9f\xff", "an indefinite length"),
    (b"\x00\x00", "bytes after the item"),
    (b"\x62\xc3", "truncated"),
    (b"\x61\xff", "text not UTF-8"),
    (b"\x81" * 20 + b"\x00", "nested too deep"),
], ids=lambda x: x if isinstance(x, str) else None)
def test_the_checker_refuses_anything_but_the_deterministic_form(wire, why):
    with pytest.raises(NotDeterministic):
        dcbor.decode(wire)
