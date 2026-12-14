"""The C spike's device (c/), in the simulation in place of device.py's:
the same interface, so the tests, the randomised runs, the fleet and the
wind farm can run on the C code. Its limits are build-time settings, so
each set of limits is its own build, made on first use.

    RECON_DEVICE=c python3 -m pytest -q poc/config-reconciliation
"""

from __future__ import annotations

import ctypes
import hashlib
import os
import subprocess

import dcbor
from recon import EMPTY, HASH_LEN, SCHEMAS, Limits, convert, h

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "c")
BUILD = os.path.join(HERE, "..", "..", "build", "recon-c")
WARNINGS = ["-Wall", "-Wextra", "-Werror", "-Wpedantic", "-Wshadow", "-Wstrict-prototypes",
            "-Wmissing-prototypes", "-Wcast-qual", "-Wwrite-strings", "-Wundef"]

TYPES = ["state", "state/ack", "audit", "audit/ack", "change", "fetch", "content"]
RESULTS = ["ok", "not allowed", "clock", "domain", "signature", "device", "expired", "licence id", "invalid",
           "full"]

HASH = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t,
                        ctypes.POINTER(ctypes.c_uint8))
VALID = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32,
                         ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
CONVERT = ctypes.CFUNCTYPE(ctypes.c_long, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32,
                           ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint8),
                           ctypes.c_size_t)
VERIFY = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t,
                          ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint8),
                          ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t))
SEND = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
KEEP = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_int, ctypes.c_int)


class Hooks(ctypes.Structure):
    _fields_ = [("ctx", ctypes.c_void_p), ("hash", HASH), ("valid", VALID), ("convert", CONVERT),
                ("verify", VERIFY), ("send", SEND), ("keep", KEEP)]


def defines(limits: Limits) -> list[str]:
    return [f"-DRECON_MAX_DOMAINS={limits.domains}", f"-DRECON_DOMAIN_BYTES={limits.domain_bytes}",
            f"-DRECON_LOCAL_EDITS={int(limits.local_edits)}", f"-DRECON_AUDIT_EVENTS={limits.audit_events}",
            f"-DRECON_LICENCE_ID_BYTES={limits.licence_id_bytes}", f"-DRECON_REASONS={int(limits.reasons)}",
            f"-DRECON_MAX_PACKET={limits.max_packet}", f"-DRECON_HASH_BYTES={HASH_LEN}"]


_libs: dict[Limits, ctypes.CDLL] = {}


def library(limits: Limits) -> ctypes.CDLL:
    """The C device built for these limits, with the client's warnings."""
    if limits in _libs:
        return _libs[limits]
    name = "_".join(d.split("=")[1] for d in defines(limits))
    path = os.path.join(BUILD, f"recon-{name}.so")
    sources = [os.path.join(SRC, f) for f in ("recon_test.c", "recon_cbor.c")]
    deps = sources + [os.path.join(SRC, f) for f in ("recon_device.c", "recon_device.h", "recon_cbor.h",
                                                    "recon_config.h")]
    if not os.path.exists(path) or os.path.getmtime(path) < max(map(os.path.getmtime, deps)):
        os.makedirs(BUILD, exist_ok=True)
        tmp = f"{path}.{os.getpid()}"
        subprocess.run(["gcc", "-std=c99", "-O2", "-g", "-shared", "-fPIC", *WARNINGS, *defines(limits),
                        "-I", SRC, "-o", tmp, *sources], check=True)
        os.replace(tmp, path)
    lib = ctypes.CDLL(path)
    p = ctypes.c_void_p
    lib.recon_test_size.restype = ctypes.c_size_t
    lib.recon_test_dump.restype = ctypes.c_size_t
    lib.recon_test_dump.argtypes = [p, p, ctypes.c_size_t]
    lib.recon_test_waiting.argtypes = [p]
    lib.recon_test_set_count.argtypes = [p, ctypes.c_uint32]
    lib.recon_init.argtypes = [p, p, ctypes.c_char_p, ctypes.c_bool]
    lib.recon_add_domain.argtypes = [p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_size_t]
    lib.recon_update_schema.argtypes = [p, ctypes.c_char_p, ctypes.c_uint32]
    lib.recon_connect.argtypes = lib.recon_disconnect.argtypes = lib.recon_resend.argtypes = [p]
    lib.recon_resend.restype = ctypes.c_bool
    lib.recon_receive.argtypes = [p, ctypes.c_int, ctypes.c_char_p, ctypes.c_size_t]
    lib.recon_local_edit.argtypes = [p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p,
                                     ctypes.c_size_t, ctypes.c_uint64, ctypes.c_int32]
    _libs[limits] = lib
    return lib


class CDevice:
    def __init__(self, serial: str, firmware: dict[str, int], verifier=None, limits: Limits = Limits()):
        if limits.local_edits and verifier is None:
            raise ValueError("local edits need a licence verifier")
        self.serial = serial
        self.firmware = dict(firmware)
        self.verifier = verifier
        self.limits = limits
        self.online = False
        self.out: list[tuple[str, dict]] = []
        self._lib = library(limits)
        self._mem = ctypes.create_string_buffer(self._lib.recon_test_size())
        self._dump_size = limits.domains * (limits.domain_bytes + 64) + limits.audit_events * 256 + 64
        self._serial = serial.encode()
        self._why = "ok"
        self._error: BaseException | None = None
        self._edits = 0
        self._overwrote: list = []
        self._view: dict | None = None
        self._hooks = Hooks(None, HASH(self._hash), VALID(self._valid), CONVERT(self._convert),
                            VERIFY(self._verify), SEND(self._send), KEEP(self._keep))
        self._call(self._lib.recon_init, self._serial, False)

    # --- The hooks -----------------------------------------------------------------------

    def _guard(fn):   # noqa: N805: a decorator, for the hooks
        """An exception in a hook can't cross C: kept, and raised after."""
        def hook(self, *args):
            try:
                return fn(self, *args)
            except BaseException as e:   # noqa: BLE001
                self._error = self._error or e
                return 0
        return hook

    @_guard
    def _hash(self, _ctx, data, length, out):
        digest = hashlib.sha256(ctypes.string_at(data, length)).digest()[:HASH_LEN]
        ctypes.memmove(out, digest, HASH_LEN)

    @_guard
    def _valid(self, _ctx, domain, schema, content, length):
        return SCHEMAS[(domain.decode(), schema)].valid(dcbor.decode(ctypes.string_at(content, length)))

    @_guard
    def _convert(self, _ctx, domain, old, new, data, length, out, cap):
        converted = convert(domain.decode(), ctypes.string_at(data, length), old, new)
        if len(converted) > cap:
            return -1
        ctypes.memmove(out, converted, len(converted))
        return len(converted)

    @_guard
    def _verify(self, _ctx, licence, length, device, domain, now, out, cap, out_len):
        licence_id, why = self.verifier(ctypes.string_at(licence, length), device.decode(), domain.decode(), now)
        self._why = why
        if licence_id is None:
            return RESULTS.index(why) if why in RESULTS else RESULTS.index("signature")
        raw = licence_id.encode()
        ctypes.memmove(out, raw, min(len(raw), cap))
        out_len[0] = len(raw)
        return 0

    @_guard
    def _send(self, _ctx, kind, payload, length):
        wire = ctypes.string_at(payload, length)
        msg = dcbor.decode(wire)              # deterministic, or the checker raises
        assert dcbor.encode(msg) == wire      # and written as every producer would
        self.out.append((TYPES[kind], msg))

    @_guard
    def _keep(self, _ctx, what, index):
        pass

    def _call(self, fn, *args):
        self._view = None
        self._error = None
        result = fn(ctypes.byref(self._mem), *args) if fn is not self._lib.recon_init else \
            fn(ctypes.byref(self._mem), ctypes.byref(self._hooks), *args)
        if self._error is not None:
            raise self._error
        return result

    # --- device.py's interface --------------------------------------------------------------

    @property
    def flash(self) -> dict:
        if self._view is None:
            buf = ctypes.create_string_buffer(self._dump_size)
            n = self._lib.recon_test_dump(ctypes.byref(self._mem), buf, len(buf))
            dump = dcbor.decode(buf.raw[:n])
            self._view = {"domains": dump["domains"], "audit": dump["audit"], "lost": dump["lost"],
                          "trusted_time": dump["trusted"], "report_block": dump["block"], "edits": self._edits,
                          "overwrote": self._overwrote}
        return self._view

    @property
    def unacked(self) -> dict:
        """The reports waiting for an acknowledgement. The C device keeps
        no copies, only which domains' latest reports wait: one entry for
        each, and one for a full report."""
        return dict.fromkeys(range(self._lib.recon_test_waiting(ctypes.byref(self._mem))))

    @property
    def count(self) -> int:
        raise AttributeError("write-only: the C device's count is in its RAM")

    @count.setter
    def count(self, n: int) -> None:
        self._lib.recon_test_set_count(ctypes.byref(self._mem), n)

    def entry(self, domain: str) -> dict:
        d = self.flash["domains"][domain]
        e = {"schema": d["schema"], "content": h(d["content"]), "n": d["n"], "e": d["e"]}
        if "from" in d:
            e["from"] = d["from"]
        return e

    def manufacture(self, profile: dict[str, bytes] | None) -> None:
        profile = profile or {}
        assert len(self.firmware) <= self.limits.domains
        for domain, version in self.firmware.items():
            got = self._call(self._lib.recon_add_domain, domain.encode(), version, profile.get(domain, EMPTY),
                             len(profile.get(domain, EMPTY)))
            if got != 0:
                raise ValueError(RESULTS[got])

    def connect(self) -> None:
        self.online = True
        self.out.append(("register", {"config": self.limits.announce()}))
        self._call(self._lib.recon_connect)

    def disconnect(self) -> None:
        self.online = False
        self._call(self._lib.recon_disconnect)

    def restart(self) -> None:
        self.online = False
        self.out.clear()
        self._call(self._lib.recon_init, self._serial, True)

    def resend(self) -> bool:
        if not self.online:
            return False
        return self._call(self._lib.recon_resend)

    def receive(self, kind: str, msg: dict) -> None:
        wire = dcbor.encode(msg)
        before = None
        if kind == "change" and msg.get("domain") in self.flash["domains"]:
            before = dict(self.flash["domains"][msg["domain"]])
        self._call(self._lib.recon_receive, TYPES.index(kind), wire, len(wire))
        if before is not None and before["e"] > 0 and "rebase" not in msg:
            after = self.flash["domains"][msg["domain"]]
            if after["n"] == msg["n"] and before["n"] != msg["n"]:
                # Local edits overwritten: allowed only by an agent's decision.
                self._overwrote.append((msg["domain"], h(before["content"])))
                self._view = None

    def local_edit(self, domain: str, content: bytes, licence: bytes, now: int, reason: int | None = None) -> str:
        self._why = "ok"
        got = self._call(self._lib.recon_local_edit, domain.encode(), content, len(content), licence, len(licence),
                         now, -1 if reason is None else reason)
        if got == 0:
            self._edits += 1
            self._view = None
            return "ok"
        if RESULTS[got] in ("signature", "device", "expired") or (RESULTS[got] == "domain" and self._why != "ok"):
            return self._why
        return RESULTS[got]

    def firmware_update(self, firmware: dict[str, int]) -> None:
        for domain, new in firmware.items():
            if domain not in self.flash["domains"]:
                got = self._call(self._lib.recon_add_domain, domain.encode(), new, EMPTY, len(EMPTY))
            else:
                got = self._call(self._lib.recon_update_schema, domain.encode(), new)
            if got != 0:
                raise ValueError(RESULTS[got])
        self.firmware = dict(firmware)
