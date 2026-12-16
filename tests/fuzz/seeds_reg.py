#!/usr/bin/env python3
"""Seeds for fuzz_reg: the cloud's side of registration and the simple
model's configuration, in the fuzz target's input format,
{ kind, len[2], payload }... (fuzz_reg.c).

    python3 -I tests/fuzz/seeds_reg.py tests/fuzz/corpus/fuzz_reg
"""
import json
import pathlib
import struct
import sys

ACK, CONFIG, TIME, ACK_REQ = range(4)
TELEMETRY, DEBUG, MQTT, OTHER = range(4)
REQ = "########"   # the target puts the registration's request ID here


def msg(kind, payload, domain=0):
    if isinstance(payload, dict):
        payload = json.dumps(payload, separators=(",", ":")).encode()
    return struct.pack(">BH", kind | domain << 2, len(payload)) + payload


def config(domain, version, settings):
    return msg(CONFIG, {"v": 1, "version": version, "settings": settings}, domain)


STORED = msg(ACK_REQ, {"v": 1, "req": REQ, "result": "stored", "time": "2026-12-08T10:00:00Z"})

SEEDS = {
    "stored": STORED,
    "kept": msg(ACK_REQ, {"v": 1, "req": REQ, "result": "kept"}),
    "refused": msg(ACK_REQ, {"v": 1, "req": REQ, "result": "refused", "reason": "unknown device"}),
    "refused_no_reason": msg(ACK_REQ, {"v": 1, "req": REQ, "result": "refused"}),
    "ack_other_req": msg(ACK, {"v": 1, "req": "0badc0de", "result": "stored"}),
    "ack_no_req": msg(ACK, {"v": 1, "result": "stored"}),
    "ack_not_json": msg(ACK, b'{"v":1,"req":'),
    "ack_late": msg(TIME, b"", 3) + STORED,
    "telemetry": STORED + config(TELEMETRY, "13", {"interval_s": 30, "on": True}),
    "telemetry_refused": STORED + config(TELEMETRY, "13", {"interval_s": 0}),
    "telemetry_wrong_type": STORED + config(TELEMETRY, "2", {"interval_s": "30", "on": 1}),
    "debug": STORED + config(DEBUG, "8", {"level": {"core": "off", "reg": "info"}}),
    "mqtt": STORED + config(MQTT, "4", {"backoff": {"base_ms": 2000, "max_ms": 600000}}),
    "other_domain": STORED + config(OTHER, "7", {}),
    "settings_not_object": STORED + msg(CONFIG, {"v": 1, "version": "7", "settings": 3}),
    "bad_version": STORED + msg(CONFIG, {"v": 1, "version": "a b", "settings": {}}),
    "before_registered": config(TELEMETRY, "1", {"interval_s": 60}) + STORED,
    "many": STORED + b"".join(config(TELEMETRY, str(i), {"interval_s": 10 + i}) for i in range(8)),
}


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    for name, data in SEEDS.items():
        (out / name).write_bytes(data)


if __name__ == "__main__":
    main()
