"""What the device, the cloud and the tools share: hashes, schemas with
their conversions, and licences."""

from __future__ import annotations

import hashlib
from dataclasses import dataclass, field
from typing import Callable

from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey
from cryptography.exceptions import InvalidSignature

import dcbor

HASH_LEN = 16   # 128 bits; 32 for the full SHA-256 (the draft, 2.2)

# The limits (the draft, 2.2): a component whose configuration is larger
# owns several domains.
V = 1   # the protocol's version, in every payload; the message type is in the topic
MAX_DOMAINS = 16
MAX_DOMAIN_BYTES = 1024


def h(content: bytes) -> bytes:
    return hashlib.sha256(content).digest()[:HASH_LEN]


EMPTY = dcbor.encode({})          # the empty domain (the draft, 2.4)
EMPTY_HASH = h(EMPTY)


# --- Schemas ----------------------------------------------------------------

# A field: (type, required). Types: int, bool, str, or a list of a schema
# (a dict of fields) for a list of maps.
Fields = dict[str, tuple[object, bool]]


@dataclass(frozen=True)
class Schema:
    domain: str
    version: int
    fields: Fields
    # From the previous version: None if compatible (the content stays as
    # it is), else a function of the decoded content.
    convert: Callable[[dict], dict] | None = None

    def valid(self, value) -> bool:
        """The empty domain is valid in every schema: no configuration."""
        return value == {} or _valid(self.fields, value)


def _valid(fields: Fields, value) -> bool:
    if not isinstance(value, dict) or not set(value) <= set(fields):
        return False
    for name, (kind, required) in fields.items():
        if name not in value:
            if required:
                return False
            continue
        v = value[name]
        if isinstance(kind, dict):
            if not isinstance(v, list) or not all(_valid(kind, x) for x in v):
                return False
        elif kind is int:
            if not isinstance(v, int) or isinstance(v, bool):
                return False
        elif not isinstance(v, kind):
            return False
    return True


RULE = {"name": (str, True), "dir": (str, True), "from": (str, True), "to": (str, True), "qos": (int, True)}

SCHEMAS: dict[tuple[str, int], Schema] = {}


def schema(domain: str, version: int, fields: Fields, convert=None) -> Schema:
    s = Schema(domain, version, fields, convert)
    SCHEMAS[(domain, version)] = s
    return s


schema("telemetry", 1, {"enabled": (bool, True), "interval_s": (int, False)})
schema("telemetry", 2, {"enabled": (bool, True), "interval_s": (int, False), "batch": (int, False)})  # compatible
def _seconds_to_ms(c: dict) -> dict:
    c = dict(c)
    if "interval_s" in c:
        c["interval_ms"] = c.pop("interval_s") * 1000
    return c


schema("telemetry", 3, {"enabled": (bool, True), "interval_ms": (int, False), "batch": (int, False)},
       convert=_seconds_to_ms)   # incompatible
schema("fwd", 1, {"rules": (RULE, True)})
schema("mqtt", 1, {"keep_alive_s": (int, True), "backoff_min_ms": (int, True), "backoff_max_ms": (int, True),
                   "refused_delay_s": (int, True)})
schema("debug", 1, {"level": (int, True)})

# Phase 3's complex domain: a multichannel sensor's calibration, unique to
# each device, in fixed point, split over as many domains as the limit asks.
CHANNEL = {"ch": (int, True), "offset": (int, True), "gain": (int, True), "tc": (int, True)}
CAL_DOMAINS = [f"cal{i}" for i in range(8)]
for _d in CAL_DOMAINS:
    schema(_d, 1, {"channels": (CHANNEL, True)})


def convert(domain: str, content: bytes, old: int, new: int) -> bytes:
    """The conversion the firmware and the cloud both run: content in
    schema `old` to `new`, through every version between."""
    value = dcbor.decode(content)
    for v in range(old + 1, new + 1):
        s = SCHEMAS[(domain, v)]
        if s.convert is not None and value != {}:
            value = s.convert(value)
    return dcbor.encode(value)


# --- Licences (the draft, 2.8) ---------------------------------------------------

@dataclass
class LicensingServer:
    key: Ed25519PrivateKey = field(default_factory=Ed25519PrivateKey.generate)

    @property
    def public(self) -> Ed25519PublicKey:
        return self.key.public_key()

    def issue(self, licence_id: str, device: str, domains: list[str], not_after: int) -> bytes:
        body = dcbor.encode({"id": licence_id, "device": device, "domains": sorted(domains),
                             "not_after": not_after})
        return dcbor.encode({"body": body, "sig": self.key.sign(body)})


def verify_licence(public: Ed25519PublicKey, licence: bytes, device: str, domain: str,
                   now: int) -> tuple[dict | None, str]:
    """The licence's body, or None and why not."""
    try:
        outer = dcbor.decode(licence)
        public.verify(outer["sig"], outer["body"])
        body = dcbor.decode(outer["body"])
    except (dcbor.NotDeterministic, InvalidSignature, KeyError, TypeError):
        return None, "signature"
    if body["device"] != device:
        return None, "device"
    if domain not in body["domains"]:
        return None, "domain"
    if now > body["not_after"]:
        return None, "expired"
    return body, "ok"
