#!/usr/bin/env python3
"""Check the device interface's contract: the JSON Schemas in schemas/,
asyncapi.yaml, what every device shares, asyncapi-recon.yaml, the
reconciled configuration model, asyncapi-simple.yaml, the simple one, and
asyncapi-site.yaml, the draft for a site's gateway.

    python3 api/check_api.py [--asyncapi-schema PATH]

It checks that:
- every schema is a valid JSON Schema draft-07, the newest AsyncAPI's
  tools read, and its examples pass it;
- in each AsyncAPI document, every `$ref` resolves, inside the document or
  to a schema file;
- every message example passes its payload schema;
- every channel's address parameters are declared, and only those;
- the health report's fields each have a number, `x-number`, which no other
  of the same object has, and which isn't in its `x-reserved`; its values
  with numbers have one each, the reasons the log contract's; and its
  examples are within HLT-7's size;
- with --asyncapi-schema, each document is valid against AsyncAPI's own
  JSON Schema for 3.0.0 (3.0.0-without-$id.json from
  github.com/asyncapi/spec-json-schemas).

The system tests use payload_validator() to check what the device sends and
what the test's cloud handler sends back. Reconciliation's messages, and a
site's, are CBOR: cbor_as_json() shows a decoded one as its schemas describe it, a
byte string as lower-case hex.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import tomllib
from pathlib import Path
from typing import Any
from urllib.parse import urljoin

import yaml
from jsonschema import Draft7Validator, FormatChecker
from referencing import Registry, Resource

API = Path(__file__).resolve().parent
SCHEMAS = API / "schemas"
LOG_CONTRACT = API.parent / "docs" / "log-events.toml"
HEALTH_MAX = 1200  # bytes, without spaces (HLT-7)
DOCUMENTS = tuple(API / f"asyncapi{name}.yaml" for name in ("", "-recon", "-simple", "-site"))


def load_schemas() -> dict[Path, dict[str, Any]]:
    return {path: json.loads(path.read_text()) for path in sorted(SCHEMAS.rglob("*.schema.json"))}


def registry(schemas: dict[Path, dict[str, Any]]) -> Registry:
    resources = [(schema["$id"], Resource.from_contents(schema)) for schema in schemas.values()]
    return Registry().with_resources(resources)


def schema_id(path: Path, schemas: dict[Path, dict[str, Any]]) -> str:
    return schemas[path.resolve()]["$id"]


def payload_validator(name: str) -> Draft7Validator:
    """A validator for one schema file, by its path in schemas/, such as
    "register.schema.json" or "simple/config-ack.schema.json"."""
    schemas = load_schemas()
    return Draft7Validator(
        schemas[SCHEMAS / name], registry=registry(schemas), format_checker=FormatChecker()
    )


def cbor_as_json(value: Any) -> Any:
    """A decoded CBOR item as the recon schemas describe it: each byte
    string as its bytes in lower-case hex, the rest as it is."""
    if isinstance(value, bytes):
        return value.hex()
    if isinstance(value, dict):
        return {key: cbor_as_json(item) for key, item in value.items()}
    if isinstance(value, list):
        return [cbor_as_json(item) for item in value]
    return value


def file_refs_to_ids(node: Any, base: Path, schemas: dict[Path, dict[str, Any]]) -> Any:
    """Replace refs to schema files, relative to asyncapi.yaml, with the files' $id."""
    if isinstance(node, dict):
        out = {}
        for key, value in node.items():
            if key == "$ref" and isinstance(value, str) and not value.startswith("#"):
                file, _, fragment = value.partition("#")
                value = schema_id(base / file, schemas) + (f"#{fragment}" if fragment else "")
            out[key] = file_refs_to_ids(value, base, schemas)
        return out
    if isinstance(node, list):
        return [file_refs_to_ids(item, base, schemas) for item in node]
    return node


def pointer(document: Any, ref: str) -> Any:
    node = document
    for part in ref.removeprefix("#/").split("/"):
        part = part.replace("~1", "/").replace("~0", "~")
        node = node[part]
    return node


def refs(node: Any, where: str = "") -> list[tuple[str, str]]:
    found = []
    if isinstance(node, dict):
        for key, value in node.items():
            if key == "$ref" and isinstance(value, str):
                found.append((where, value))
            else:
                found += refs(value, f"{where}/{key}")
    elif isinstance(node, list):
        for n, item in enumerate(node):
            found += refs(item, f"{where}/{n}")
    return found


def check_numbers(node: Any, where: str = "") -> list[str]:
    """The numbers of a schema's fields and values, for a CBOR form."""
    problems: list[str] = []
    if isinstance(node, list):
        return [p for n, item in enumerate(node) for p in check_numbers(item, f"{where}/{n}")]
    if not isinstance(node, dict):
        return problems
    if isinstance(fields := node.get("properties"), dict):
        taken = {number: "x-reserved" for number in node.get("x-reserved", [])}
        for name, field in fields.items():
            number = field.get("x-number")
            if not isinstance(number, int) or number < 0:
                problems.append(f"{where}/{name}: no x-number")
            elif number in taken:
                problems.append(f"{where}/{name}: x-number {number} is {taken[number]}'s")
            else:
                taken[number] = name
    if "enum" in node:
        numbers = node.get("x-numbers", {})
        if list(numbers) != node["enum"] or len(set(numbers.values())) != len(numbers):
            problems.append(f"{where}: x-numbers doesn't give each value a number of its own")
    for key, value in node.items():
        if key not in ("examples", "x-numbers"):
            problems += check_numbers(value, f"{where}/{key}")
    return problems


def check_health(schema: dict[str, Any]) -> list[str]:
    problems = check_numbers(schema)
    reasons = tomllib.loads(LOG_CONTRACT.read_text())["values"]["reason"]
    if schema["definitions"]["reason"]["x-numbers"] != {name: n for n, name in enumerate(reasons) if n}:
        problems.append("definitions/reason: not docs/log-events.toml's reasons, without `none`")
    for n, example in enumerate(schema["examples"]):
        if (size := len(json.dumps(example, separators=(",", ":")).encode())) > HEALTH_MAX:
            problems.append(f"example {n}: {size} bytes, over {HEALTH_MAX}")
    return [f"schemas/health.schema.json: {p}" for p in problems]


def check(asyncapi_schema: Path | None) -> list[str]:
    problems: list[str] = []
    schemas = load_schemas()
    reg = registry(schemas)

    for path, schema in schemas.items():
        name = path.relative_to(API)
        try:
            Draft7Validator.check_schema(schema)
        except Exception as e:  # SchemaError
            problems.append(f"{name}: not a valid JSON Schema: {e}")
            continue
        if schema.get("$schema") != "http://json-schema.org/draft-07/schema#":
            problems.append(f"{name}: $schema must be draft-07, which AsyncAPI's parser reads")
        if not schema["$id"].endswith("/" + str(path.relative_to(API))):
            problems.append(f"{name}: $id {schema['$id']} doesn't end with its path")
        validator = Draft7Validator(schema, registry=reg, format_checker=FormatChecker())
        for n, example in enumerate(schema.get("examples", [])):
            for error in validator.iter_errors(example):
                problems.append(f"{name}: example {n}: {error.message}")

    problems += check_health(schemas[SCHEMAS / "health.schema.json"])
    for path in DOCUMENTS:
        problems += check_document(path, schemas, reg, asyncapi_schema)
    return problems


def check_document(path: Path, schemas: dict[Path, dict[str, Any]], reg: Registry,
                   asyncapi_schema: Path | None) -> list[str]:
    problems: list[str] = []
    doc = path.name
    document = yaml.safe_load(path.read_text())
    if asyncapi_schema is not None:
        meta = json.loads(asyncapi_schema.read_text())
        for error in Draft7Validator(meta).iter_errors(document):
            problems.append(f"{doc}: AsyncAPI 3.0.0: {error.json_path}: {error.message}")

    for where, ref in refs(document):
        if ref.startswith("#"):
            try:
                pointer(document, ref)
            except (KeyError, IndexError, TypeError):
                problems.append(f"{doc}{where}: $ref {ref} doesn't resolve")
        else:
            file = (API / ref.partition("#")[0]).resolve()
            if file not in schemas:
                problems.append(f"{doc}{where}: $ref {ref}: no such schema file")

    for name, channel in document.get("channels", {}).items():
        in_address = set(re.findall(r"{(\w+)}", channel["address"]))
        declared = set(channel.get("parameters", {}))
        if in_address != declared:
            problems.append(f"{doc}: channel {name}: address parameters {sorted(in_address)}, "
                            f"declared {sorted(declared)}")

    for name, message in document.get("components", {}).get("messages", {}).items():
        payload = message["payload"]
        if payload.get("schemaFormat") != "application/schema+json;version=draft-07":
            problems.append(f"{doc}: message {name}: payload isn't JSON Schema draft-07")
            continue
        schema = file_refs_to_ids(payload["schema"], API, schemas)
        schema = {"$schema": "http://json-schema.org/draft-07/schema#", **schema}
        validator = Draft7Validator(schema, registry=reg, format_checker=FormatChecker())
        if not message.get("examples"):
            problems.append(f"{doc}: message {name}: no examples")
        for example in message.get("examples", []):
            for error in validator.iter_errors(example["payload"]):
                problems.append(f"{doc}: message {name}, example {example.get('name')}: {error.message}")
    return problems


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--asyncapi-schema", type=Path, help="AsyncAPI's JSON Schema for 3.0.0")
    args = parser.parse_args()
    problems = check(args.asyncapi_schema)
    for problem in problems:
        print(problem, file=sys.stderr)
    schemas = len(load_schemas())
    print(f"{schemas} schemas, {len(DOCUMENTS)} AsyncAPI documents: " + ("OK" if not problems else f"{len(problems)} problems"))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
