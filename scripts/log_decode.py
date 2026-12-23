#!/usr/bin/env python3
"""Decode a device's compact log records into JSON lines (LOG-3).

A device built without log text writes records such as

    ~I 0102 2=5 3=0

(pal/include/iotc_log_compact.h). This turns each into the JSON line the
Linux PAL prints, with names from pal/include/iotc_log_ids.h:

    {"level":"info","module":"core","event":"conn.state","state":"connected","reason":"none"}

Other lines, such as a console's own output, pass through unchanged. Reads
the files named, or standard input; writes standard output.

    scripts/log_decode.py capture.txt
    picocom -b 115200 /dev/ttyUSB0 | scripts/log_decode.py

The record log.contract gives the contract version the device was built
with; a version other than this table's is reported on standard error, as
its names may be wrong.
"""
import json
import pathlib
import re
import sys

IDS = pathlib.Path(__file__).resolve().parent.parent / "pal" / "include" / "iotc_log_ids.h"
LEVELS = {"E": "error", "W": "warn", "I": "info", "D": "debug"}
RECORD = re.compile(r"~([EWID]) ([0-9A-Fa-f]{4})((?: [0-9]+=(?:-?[0-9]+|[tf]|\"(?:[^\"\\]|\\.)*\"))*)( \+)?\s*$")
FIELD = re.compile(r" ([0-9]+)=(-?[0-9]+|[tf]|\"(?:[^\"\\]|\\.)*\")")
ITEM = re.compile(r"X\((\w+),\s*(0x[0-9A-Fa-f]+|[0-9]+),\s*\"([^\"]+)\"(?:,\s*(\w+))?\)")


class Contract:
    """The lists of iotc_log_ids.h: X(SYMBOL, number, "name"[, VOCABULARY])."""

    def __init__(self, text):
        self.version = int(re.search(r"#define IOTC_LOG_CONTRACT_VERSION ([0-9]+)", text).group(1))
        lists = {}
        for m in re.finditer(r"#define (IOTC_LOG_\w+)\(X\)((?:[^\n]*\\\n)*[^\n]*)", text):
            lists[m.group(1)] = [(s, int(n, 0), name, v) for s, n, name, v in ITEM.findall(m.group(2))]
        self.modules = {n: name for _, n, name, _ in lists["IOTC_LOG_MODULES"]}
        self.events = {n: name for _, n, name, _ in lists["IOTC_LOG_EVENTS"]}
        vocabs = {s: n for s, n, _, _ in lists["IOTC_LOG_VOCABS"]}
        self.vocabs = {n: name for _, n, name, _ in lists["IOTC_LOG_VOCABS"]}
        self.keys = {n: (name, vocabs[v]) for _, n, name, v in lists["IOTC_LOG_KEYS"]}
        self.values = {(vocabs[s], n): name for s, n, name, _ in lists["IOTC_LOG_VALUES"]}

    def value(self, key, raw):
        if raw in ("t", "f"):
            return raw == "t"
        if raw.startswith('"'):
            return unescape(raw[1:-1])
        number = int(raw)
        vocab = self.keys.get(key, (None, 0))[1]
        return self.values.get((vocab, number), number) if vocab else number

    def decode(self, line):
        m = RECORD.match(line)
        if m is None:
            return None
        event_id = int(m.group(2), 16)
        out = {
            "level": LEVELS[m.group(1)],
            "module": self.modules.get(event_id >> 8, f"0x{event_id >> 8:02X}"),
            "event": self.events.get(event_id, f"0x{event_id:04X}"),
        }
        for key, raw in FIELD.findall(m.group(3)):
            key = int(key)
            out[self.keys[key][0] if key in self.keys else f"k{key}"] = self.value(key, raw)
        if m.group(4):
            out["truncated"] = True
        return out


def unescape(s):
    out = []
    i = 0
    while i < len(s):
        if s[i] == "\\" and s[i + 1] == "x":
            out.append(chr(int(s[i + 2:i + 4], 16)))
            i += 4
        elif s[i] == "\\":
            out.append(s[i + 1])
            i += 2
        else:
            out.append(s[i])
            i += 1
    return "".join(out)


def main(argv):
    contract = Contract(IDS.read_text())
    files = [open(name, encoding="utf-8", errors="replace") for name in argv[1:]] or [sys.stdin]
    for f in files:
        for line in f:
            line = line.rstrip("\r\n")
            record = contract.decode(line)
            if record is None:
                print(line)
                continue
            if record["event"] == "log.contract" and record.get("version") != contract.version:
                print(f"log_decode: the device's log contract is version {record.get('version')}, "
                      f"this table's {contract.version}: names may be wrong", file=sys.stderr)
            print(json.dumps(record, separators=(",", ":")))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
