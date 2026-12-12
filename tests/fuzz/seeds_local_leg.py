#!/usr/bin/env python3
"""Seeds for fuzz_local_leg: a broker's side of a few sessions, in the fuzz
target's input format, { cut, ops, step, bytes[cut] }... (fuzz_local_leg.c).

    python3 -I tests/fuzz/seeds_local_leg.py tests/fuzz/corpus/fuzz_local_leg
"""
import pathlib
import struct
import sys

ACK_OLDEST, ACK_NEWEST, PUBLISH_1, PUBLISH_0, RETAIN, DISCONNECT, SEND_HALF, CLOSE = (1 << i for i in range(8))


def packet(first, body):
    n, length = len(body), b""
    while True:
        byte, n = n % 128, n // 128
        length += bytes([byte | (0x80 if n else 0)])
        if not n:
            return bytes([first]) + length + body


def connack(session, props=b""):
    return packet(0x20, bytes([1 if session else 0, 0, len(props)]) + props)


def content_type(text):
    return b"\x03" + struct.pack(">H", len(text)) + text


UTF8 = b"\x01\x01"
EXPIRY = b"\x02\x00\x00\x00\x3c"   # 60 s
USER = b"\x26\x00\x01k\x00\x01v"   # passed over: the leg keeps none
CORRELATION = b"\x09\x00\x02id"


SUBACK = packet(0x90, b"\x00\x01\x00\x01")
PINGRESP = packet(0xD0, b"")


def publish(qos, pid, topic, payload, dup=False, retain=False, props=b""):
    t = topic.encode()
    body = struct.pack(">H", len(t)) + t + (struct.pack(">H", pid) if qos else b"") + bytes([len(props)]) + props
    body += payload
    return packet(0x30 | (8 if dup else 0) | (qos << 1) | (1 if retain else 0), body)


def puback(pid, reason=None):
    return packet(0x40, struct.pack(">H", pid) + (bytes([reason, 0]) if reason is not None else b""))


def chunk(data=b"", ops=0, step=0):
    out = b""
    while True:   # a cut is one byte: longer reads go in pieces
        out += bytes([min(len(data), 255), ops, step]) + data[:255]
        data = data[255:]
        if not data:
            return out


SEEDS = {
    # A kept session: up messages acknowledged, down QoS 1 publishes and
    # their PUBACKs (the leg's first IDs are 2 and 3), a keep-alive.
    "resumed": chunk(connack(True), PUBLISH_1)
    + chunk(publish(1, 7, "cloud/out/a", b"hello"), ACK_OLDEST | PUBLISH_1)
    + chunk(publish(0, 0, "cloud/out/s", b"x"), PUBLISH_0 | RETAIN)
    + chunk(puback(2) + puback(3, 0x87), 0, 60)
    + chunk(PINGRESP, ACK_NEWEST, 10),
    # A new session: SUBSCRIBE, SUBACK, messages before and after it.
    "new": chunk(connack(False))
    + chunk(publish(1, 1, "cloud/out/a", b"early"))
    + chunk(SUBACK + publish(1, 2, "cloud/out/b", b"two", dup=True), ACK_OLDEST | ACK_NEWEST),
    # The broker's limits: Receive Maximum 1, Maximum Packet Size 40, Server
    # Keep Alive 2 s, no retain; then down publishes against them.
    "limits": chunk(connack(True, b"\x21\x00\x01\x27\x00\x00\x00\x28\x13\x00\x02\x25\x00"),
                    PUBLISH_1 | PUBLISH_0 | RETAIN)
    + chunk(b"", PUBLISH_1, 30)
    + chunk(puback(2), PUBLISH_1, 30),
    # A lost connection with QoS 1 down in flight, then the session kept:
    # sent again with DUP, then acknowledged.
    "again": chunk(connack(True), PUBLISH_1)
    + chunk(b"", PUBLISH_1 | CLOSE)
    + chunk(connack(True), PUBLISH_1 | SEND_HALF)
    + chunk(puback(2), PUBLISH_1)
    + chunk(puback(3) + puback(4), DISCONNECT),
    # The broker refuses, then ends a session; a Maximum QoS of 0.
    # Down messages with properties (FWD-13): each the leg keeps, one of
    # each together with those it passes over, a content type at
    # IOTC_CONTENT_TYPE_MAX (64 by default) and one over it; then
    # acknowledged.
    "props": chunk(connack(True), PUBLISH_1)
    + chunk(publish(1, 7, "cloud/out/a", b"{}", props=content_type(b"application/json") + UTF8 + EXPIRY),
            ACK_OLDEST | PUBLISH_1)
    + chunk(publish(1, 8, "cloud/out/b", b"x", props=USER + EXPIRY + CORRELATION + content_type(b"t")),
            ACK_OLDEST | PUBLISH_0)
    + chunk(publish(0, 0, "cloud/out/c", b"y", props=content_type(b"c" * 64)), PUBLISH_1)
    + chunk(publish(1, 9, "cloud/out/d", b"z", props=content_type(b"c" * 65) + UTF8), ACK_NEWEST)
    + chunk(puback(2) + puback(3), 0, 20),
    "ended": chunk(packet(0x20, b"\x00\x87\x00"))
    + chunk(connack(True))
    + chunk(packet(0xE0, b"\x00\x00"))
    + chunk(connack(True, b"\x24\x00")),
}

if __name__ == "__main__":
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SEEDS.items():
        (out / name).write_bytes(data)
