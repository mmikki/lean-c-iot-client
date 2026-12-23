#!/usr/bin/env python3
"""Check that the log contract's three forms agree (LOG-2): the numbers and
names in pal/include/iotc_log_ids.h, the contract that the tests check a
device's events against, docs/log-events.toml, and docs/log-events.md, which
says what the events mean.

    scripts/podman.sh python3 scripts/check_log_contract.py

It checks that:
- the TOML file is a valid log contract (tiny-test-harness), of the header's
  version;
- it and the header have the same modules, events with their IDs, fields and
  values;
- the document's tables have the same events, levels and fields, and give
  each field the same type.

It doesn't read the C code: whether the client logs what the contract says is
for the tests that run it.
"""
import importlib.util
import pathlib
import re
import sys

from tiny_test_harness.contract import LogContract
from tiny_test_harness.journal import HarnessError

ROOT = pathlib.Path(__file__).resolve().parent.parent
CONTRACT = ROOT / "docs" / "log-events.toml"
DOCUMENT = ROOT / "docs" / "log-events.md"
# What the document calls the types that aren't a value list, "a state".
TYPES = {"number": "integer", "signed number": "integer", "boolean": "boolean", "string": "string"}

spec = importlib.util.spec_from_file_location("log_decode", ROOT / "scripts" / "log_decode.py")
log_decode = importlib.util.module_from_spec(spec)
spec.loader.exec_module(log_decode)


def differ(what, contract, other, where):
    """The problems, if two of the contract's lists aren't the same."""
    problems = [f"{what} {name}: not in {where}" for name in contract if name not in other]
    problems += [f"{what} {name}: only in {where}" for name in other if name not in contract]
    problems += [f"{what} {name}: {contract[name]}, but {other[name]} in {where}"
                 for name in contract if name in other and contract[name] != other[name]]
    return problems


def check_header(contract, text):
    header = log_decode.Contract(text)
    values = {"log_module": tuple(header.modules[n] for n in sorted(header.modules))}
    for vocab, name in header.vocabs.items():
        if vocab:  # 0 is no vocabulary: the value is itself
            values[name] = tuple(header.values[k] for k in sorted(header.values) if k[0] == vocab)
    # A field with a vocabulary has its type from the header; the others'
    # types are the document's to say.
    fields = {name: header.vocabs[vocab] if vocab else None for name, vocab in header.keys.values()}
    own = {name: type if type in contract.values else None for name, type in contract.fields.items() if name != "module"}
    problems = [] if contract.version == header.version else [
        f"version {contract.version}, but {header.version} in the header"]
    problems += differ("event", {name: hex(rule.id or 0) for name, rule in contract.events.items()},
                       {name: hex(n) for n, name in header.events.items()}, "the header")
    problems += differ("field", own, fields, "the header")
    problems += differ("values", contract.values, values, "the header")
    return problems


def check_document(contract, text):
    rows = re.findall(r"^\| 0x([0-9A-F]{4}) \| `([\w.]+)` \| ([^|]+) \| ([^|]+) \|", text, re.M)
    problems = differ("event", {name: hex(rule.id or 0) for name, rule in contract.events.items()},
                      {name: hex(int(n, 16)) for n, name, _, _ in rows}, "the document")
    problems += differ(
        "field", {name: TYPES.get(type, type) for name, type in contract.fields.items() if name != "module"},
        {name: TYPES.get(type) or contract.fields.get(name) for name, type in
         re.findall(r"^\| [0-9]+ \| `(\w+)` \| ([^|]+) \|$", text, re.M)
         if type in TYPES or contract.fields.get(name) in contract.values}, "the document")
    cells = {name: fields for _, name, _, fields in rows}
    for _, name, level, cell in rows:
        rule = contract.events.get(name)
        if rule is None:
            continue
        levels = re.findall(r"\b(error|warn|info|debug)\b", level)
        if set(levels) != set(rule.levels):
            problems.append(f"event {name}: levels {sorted(rule.levels)}, but {sorted(set(levels))} in the document")
        # "as `conn.failed`": that event's fields too.
        same = [cells[other] for other in re.findall(r"\bas (?:for )?`([\w.]+)`", cell) if other in cells]
        words = set(re.findall(r"`(\w+)`", " ".join([cell, *same])))
        fields = {field for field in rule.types if field != "module"}
        problems += [f"event {name}: field {field}: not in the document" for field in sorted(fields - words)]
        # A word may be a value of one of the event's fields: "with `window`".
        values = {value for field in fields for value in contract.values.get(rule.types[field], ())}
        problems += [f"event {name}: field {word}: only in the document"
                     for word in sorted((words & set(contract.fields)) - fields - values)]
    return problems


def main():
    try:
        contract = LogContract.load(CONTRACT)
    except HarnessError as error:
        print(error, file=sys.stderr)
        return 1
    problems = check_header(contract, log_decode.IDS.read_text()) + check_document(contract, DOCUMENT.read_text())
    for problem in problems:
        print(f"docs/log-events.toml: {problem}", file=sys.stderr)
    print(f"{contract}: {len(contract.events)} events, {len(contract.fields)} fields: "
          + (f"{len(problems)} problems" if problems else "OK"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
