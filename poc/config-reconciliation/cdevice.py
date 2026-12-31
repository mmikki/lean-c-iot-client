"""The C spike's device (c/), in the simulation in place of device.py's:
the same interface, so the tests, the randomised runs, the fleet and the
wind farm can run on the C code. Its limits are build-time settings, so
each set of limits is its own build, made on first use. Its storage is
Storage: records written whole, which can lose power at any write.

    RECON_DEVICE=c python3 -m pytest -q poc/config-reconciliation
"""

from __future__ import annotations

import ctypes
import hashlib
import itertools
import os
import random
import subprocess

import dcbor
from device import Device
from recon import EMPTY, HASH_LEN, SCHEMAS, Limits, convert, h

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "c")   # the PoC's own C: the test shim, the PSA checks
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
RECON = os.path.join(ROOT, "src", "recon")   # the client's module, the device's side
HEADERS = os.path.join(ROOT, "include", "iotc", "recon")
BUILD = os.path.join(HERE, "..", "..", "build", "recon-c")
WARNINGS = ["-Wall", "-Wextra", "-Werror", "-Wpedantic", "-Wshadow", "-Wstrict-prototypes",
            "-Wmissing-prototypes", "-Wcast-qual", "-Wwrite-strings", "-Wundef"]

TYPES = ["state", "state/ack", "audit", "audit/ack", "change", "fetch", "content"]
RESULTS = ["ok", "not allowed", "clock", "domain", "signature", "device", "expired", "licence id", "invalid",
           "full", "storage"]

HASH = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t,
                        ctypes.POINTER(ctypes.c_uint8))
VALID = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32,
                         ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
VERIFY = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t,
                          ctypes.c_char_p, ctypes.c_char_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint8),
                          ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t))
SEND = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_int, ctypes.POINTER(ctypes.c_uint8),
                        ctypes.c_size_t)
APPLY = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint8),
                         ctypes.c_size_t)
READ = ctypes.CFUNCTYPE(ctypes.c_long, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_size_t,
                        ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
WRITE = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint8),
                         ctypes.c_size_t, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
RANDOM = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint8), ctypes.c_size_t)
REJECTED = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_size_t, ctypes.c_bool)
MAY_CHANGE = ctypes.CFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_uint, ctypes.c_char_p, ctypes.c_bool)

# The devices' lives (the draft, 2.3): each new storage's its own, as a
# random source would give, but the same in every run of a seeded test.
LIVES = itertools.count(0x5EED0001)

E_AT = 20   # a domain header's e: after format, name_len, slot, has_from, len, reserved, crc, schema, n

# The replay on a target (fw/): with RECORDING a list, each C device made
# appends (its limits, its trace), and the trace gets what the device was
# given and what it did. An operation is [code, arguments..., result,
# events]: the hooks' calls whose answers the replay can't compute, in
# order. fw/replay.c reads it.
RECORDING: list | None = None

# RECON_FLUSH=random: what a call owes is sent not at once, as device.py
# does, but when the simulation collects the device's messages, and then
# only one time in two, as the client's step would after several messages
# in one read: reports coalesce.
DEFERRED = os.environ.get("RECON_FLUSH") == "random"
OPS = {"new": 0, "recon_init": 1, "recon_add_domain": 2, "recon_update_schema": 3, "recon_connect": 5,
       "recon_disconnect": 6, "recon_resend": 7, "recon_receive": 8, "recon_local_edit": 9, "set_count": 10,
       "key": 11, "recon_trial": 12, "recon_answered": 13, "recon_fall_back": 14}
FALLBACKS = ("none", "before", "initial")   # recon_fallback_t
EV_SEND, EV_VALID, EV_WRITE, EV_RANDOM = 0, 1, 2, 3


def fnv(data: bytes) -> int:
    """FNV-1a, 32 bits: a write's bytes, as the replay compares them."""
    x = 0x811C9DC5
    for b in data:
        x = ((x ^ b) * 0x01000193) & 0xFFFFFFFF
    return x


class Hooks(ctypes.Structure):
    _fields_ = [("ctx", ctypes.c_void_p), ("hash", HASH), ("valid", VALID), ("verify", VERIFY),
                ("send", SEND), ("apply", APPLY), ("read", READ), ("write", WRITE), ("random", RANDOM),
                ("rejected", REJECTED), ("may_change", MAY_CHANGE)]


class Storage:
    """The platform's storage: records by number, each written whole, so
    a record is the old one or the new one (the draft, 2.5).

    cut: the number of the write at which power fails, with that write
    done (applied) or not; from then on the device is off, until a
    restart. refuse: the numbers of writes storage refuses, the device
    carrying on."""

    def __init__(self, domains: int):
        self.records: dict[int, bytes] = {}
        self.domains = domains
        self.writes = 0
        self.cut: int | None = None
        self.applied = False
        self.refuse: set[int] = set()
        self.off = False
        self.edits = 0   # local edits that happened: a domain record written with e one higher

    def read(self, rid: int) -> bytes | None:
        return self.records.get(rid)

    def write(self, rid: int, data: bytes) -> bool:
        self.applied_last = False
        if self.off:
            return False
        self.writes += 1
        if self.writes in self.refuse:
            return False
        if self.writes == self.cut:
            self.off = True
            if not self.applied:
                return False
        old = self.records.get(rid)
        if 1 <= rid <= self.domains and old is not None and \
                int.from_bytes(data[E_AT:E_AT + 4], "little") == int.from_bytes(old[E_AT:E_AT + 4], "little") + 1:
            self.edits += 1
        self.records[rid] = data
        self.applied_last = True
        return not self.off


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
    sources = [os.path.join(SRC, "recon_test.c"), os.path.join(RECON, "recon_cbor.c")]
    deps = sources + [os.path.join(RECON, "recon_device.c")] + [os.path.join(HEADERS, f) for f in ("recon_device.h", "recon_cbor.h",
                                                    "recon_config.h")]
    if not os.path.exists(path) or os.path.getmtime(path) < max(map(os.path.getmtime, deps)):
        os.makedirs(BUILD, exist_ok=True)
        tmp = f"{path}.{os.getpid()}"
        subprocess.run(["gcc", "-std=c99", "-O2", "-g", "-shared", "-fPIC", *WARNINGS, *defines(limits),
                        "-I", HEADERS, "-I", RECON, "-o", tmp, *sources], check=True)
        os.replace(tmp, path)
    lib = ctypes.CDLL(path)
    p = ctypes.c_void_p
    lib.recon_test_size.restype = ctypes.c_size_t
    lib.recon_test_dump.restype = ctypes.c_size_t
    lib.recon_test_dump.argtypes = [p, p, ctypes.c_size_t]
    lib.recon_test_waiting.argtypes = [p]
    lib.recon_test_set_count.argtypes = [p, ctypes.c_uint32]
    lib.recon_init.argtypes = [p, p, ctypes.c_char_p]
    lib.recon_add_domain.argtypes = [p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_size_t]
    lib.recon_update_schema.argtypes = [p, ctypes.c_char_p, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_size_t]
    lib.recon_read_content.restype = ctypes.c_long
    lib.recon_read_content.argtypes = [p, ctypes.c_char_p, p, ctypes.c_size_t]
    lib.recon_connect.argtypes = lib.recon_disconnect.argtypes = lib.recon_resend.argtypes = [p]
    lib.recon_resend.restype = ctypes.c_bool
    lib.recon_flush.restype = ctypes.c_bool
    lib.recon_flush.argtypes = [p]
    lib.recon_receive.argtypes = [p, ctypes.c_int, ctypes.c_char_p, ctypes.c_size_t]
    lib.recon_trial.argtypes = [p, ctypes.c_char_p]
    lib.recon_answered.restype = ctypes.c_bool
    lib.recon_fall_back.argtypes = [p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t, p]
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
        self._out: list[tuple[str, dict]] = []
        self._rng = random.Random(serial)
        self._lib = library(limits)
        self._mem = ctypes.create_string_buffer(self._lib.recon_test_size())
        self._dump_size = limits.domains * (limits.domain_bytes + 64) + limits.audit_events * 256 + 64
        self._serial = serial.encode()
        self._why = "ok"
        self._error: BaseException | None = None
        self._overwrote: list = []
        self._view: dict | None = None
        self.storage = Storage(limits.domains)
        self._hooks = Hooks(None, HASH(self._hash), VALID(self._valid), VERIFY(self._verify), SEND(self._send),
                            APPLY(self._apply), READ(self._read), WRITE(self._write), RANDOM(self._random),
                            REJECTED(), MAY_CHANGE())   # no limit (CMD-4): the model has none, and no clock
        self.trace: list | None = None
        self._events: list = []
        if RECORDING is not None and (verifier is None or hasattr(verifier, "point")):
            # A test's own verifier, not the example's, can't be replayed.
            self._point = getattr(verifier, "point", b"")
            self.trace = [[OPS["new"], serial, self._point]]
            RECORDING.append((limits, self.trace))
        self._start()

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
    def _random(self, _ctx, out, length):
        data = next(LIVES).to_bytes(8, "little")[:length].ljust(length, b"\0")
        ctypes.memmove(out, data, length)
        self._events.append([EV_RANDOM, data])

    @_guard
    def _valid(self, _ctx, domain, schema, content, length):
        ok = SCHEMAS[(domain.decode(), schema)].valid(dcbor.decode(ctypes.string_at(content, length)))
        self._events.append([EV_VALID, int(ok)])
        return ok

    @_guard
    def _verify(self, _ctx, licence, length, device, domain, now, out, cap, out_len):
        if self.trace is not None and not hasattr(self.verifier, "point"):
            self.trace.clear()   # a test's own verifier, set since: not replayed
            self.trace = None
        if self.trace is not None and self.verifier.point != self._point:
            self._point = self.verifier.point   # another licensing server's, set since
            self.trace.append([OPS["key"], self._point])
        licence_id, why = self.verifier(ctypes.string_at(licence, length), device.decode(), domain.decode(), now)
        self._why = why
        if licence_id is None:
            return RESULTS.index(why) if why in RESULTS else RESULTS.index("signature")
        raw = licence_id.encode()
        ctypes.memmove(out, raw, min(len(raw), cap))
        out_len[0] = len(raw)
        return 0

    @_guard
    def _apply(self, _ctx, domain, schema, content, length):
        pass   # the application's: the simulation reads the contents from storage

    @_guard
    def _send(self, _ctx, kind, payload, length):
        self._events.append([EV_SEND, kind, ctypes.string_at(payload, length)])
        if self.storage.off:
            return True   # power is gone
        wire = ctypes.string_at(payload, length)
        msg = dcbor.decode(wire)              # deterministic, or the checker raises
        assert dcbor.encode(msg) == wire      # and written as every producer would
        self._out.append((TYPES[kind], msg))
        return True

    @_guard
    def _read(self, _ctx, rid, offset, buf, length):
        record = self.storage.read(rid)
        if record is None:
            return -1
        part = record[offset:offset + length]
        ctypes.memmove(buf, part, len(part))
        return len(part)

    @_guard
    def _write(self, _ctx, rid, head, head_len, body, body_len):
        data = ctypes.string_at(head, head_len) + (ctypes.string_at(body, body_len) if body_len else b"")
        done = self.storage.write(rid, data)
        self._events.append([EV_WRITE, rid, fnv(data), int(self.storage.applied_last), int(done)])
        if self.storage.off:
            self.online = False   # power is gone: the link with it
        return done

    def _start(self) -> None:
        got = self._call(self._lib.recon_init, self._serial)
        if got != 0 and not self.storage.off:
            raise ValueError(RESULTS[got])
        self._trial()

    def _trial(self) -> None:
        """device.py's TRIAL, marked at each start, once the domain is there."""
        for domain in Device.TRIAL:
            if domain in self.flash["domains"]:
                self._call(self._lib.recon_trial, domain.encode())

    def _call(self, fn, *args):
        self._view = None
        self._error = None
        self._events = []
        result = fn(ctypes.byref(self._mem), *args) if fn is not self._lib.recon_init else \
            fn(ctypes.byref(self._mem), ctypes.byref(self._hooks), *args)
        # What the call owes the cloud, sent at once, as device.py does: in
        # the client, the module's step sends it.
        if not DEFERRED:
            self._lib.recon_flush(ctypes.byref(self._mem))
        if self.trace is not None:
            self._record(fn.__name__, args, int(result or 0))
        if self._error is not None:
            raise self._error
        return result

    def _record(self, name: str, args: tuple, result: int) -> None:
        if name in ("recon_connect", "recon_disconnect", "recon_receive"):
            result = 0   # void: ctypes gives what a register held
        if name == "recon_init":
            args = ()
        elif name == "recon_trial":
            args = (args[0].decode(),)
        elif name == "recon_fall_back":   # the initial content: the empty map
            args = (args[0].decode(),)
        elif name in ("recon_add_domain", "recon_update_schema"):
            args = (args[0].decode(), args[1], bytes(args[2]))
        elif name == "recon_receive":
            args = (args[0], bytes(args[1]))
        elif name == "recon_local_edit":   # reason + 1: -1, none, as 0
            args = (args[0].decode(), bytes(args[1]), bytes(args[3]), args[5], args[6] + 1)
        self.trace.append([OPS[name], *args, result, self._events])

    # --- device.py's interface --------------------------------------------------------------

    @property
    def out(self) -> list[tuple[str, dict]]:
        if DEFERRED and self._rng.random() < 0.5:
            self._error = None
            self._lib.recon_flush(ctypes.byref(self._mem))
            if self._error is not None:
                raise self._error
        return self._out

    @property
    def flash(self) -> dict:
        if self._view is None:
            buf = ctypes.create_string_buffer(self._dump_size)
            n = self._lib.recon_test_dump(ctypes.byref(self._mem), buf, len(buf))
            dump = dcbor.decode(buf.raw[:n])
            self._view = {"domains": dump["domains"], "audit": dump["audit"], "lost": dump["lost"],
                          "trusted_time": dump["trusted"], "report_block": dump["block"], "edits": self.storage.edits,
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
        if self.trace is not None:
            self.trace.append([OPS["set_count"], n, 0, []])

    # --- The fallback (step 19) ---------------------------------------------------------

    def answered(self) -> None:
        self._call(self._lib.recon_answered)

    def fall_back(self, domain: str) -> str:
        """The initial content is the empty map, as device.py's."""
        return FALLBACKS[self._call(self._lib.recon_fall_back, domain.encode(), None, 0, None)]

    def entry(self, domain: str) -> dict:
        d = self.flash["domains"][domain]
        e = {"schema": d["schema"], "content": h(d["content"]), "n": d["n"], "e": d["e"]}
        if "from" in d:
            e["from"] = d["from"]
        if "rejected" in d:
            e["rejected"] = d["rejected"]
        return e

    def manufacture(self, profile: dict[str, bytes] | None) -> None:
        profile = profile or {}
        assert len(self.firmware) <= self.limits.domains
        for domain, version in self.firmware.items():
            got = self._call(self._lib.recon_add_domain, domain.encode(), version, profile.get(domain, EMPTY),
                             len(profile.get(domain, EMPTY)))
            if got != 0:
                raise ValueError(RESULTS[got])
        self._trial()

    def connect(self) -> None:
        self.online = True
        self._out.append(("register", {"config": self.limits.announce()}))
        self._call(self._lib.recon_connect)

    def disconnect(self) -> None:
        self.online = False
        self._call(self._lib.recon_disconnect)

    def restart(self) -> None:
        """Power back, or a reset: RAM from storage."""
        self.online = False
        self._out.clear()
        self.storage.off = False
        self.storage.cut = None
        self._start()
        self._migrate()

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
            return "ok"
        if RESULTS[got] in ("signature", "device", "expired") or (RESULTS[got] == "domain" and self._why != "ok"):
            return self._why
        return RESULTS[got]

    def firmware_update(self, firmware: dict[str, int]) -> None:
        self.firmware = dict(firmware)
        self._migrate()

    def _migrate(self) -> None:
        """The firmware's domains in storage, at their schemas: at an
        update, and at each start, as power may have failed in between."""
        for domain, new in self.firmware.items():
            if domain not in self.flash["domains"]:
                got = self._call(self._lib.recon_add_domain, domain.encode(), new, EMPTY, len(EMPTY))
            elif self.flash["domains"][domain]["schema"] != new:
                # The firmware converts the content in its own buffer (2.7).
                d = self.flash["domains"][domain]
                content = convert(domain, d["content"], d["schema"], new)
                got = self._call(self._lib.recon_update_schema, domain.encode(), new, content, len(content))
            else:
                continue
            if self.storage.off:
                return   # power is gone: the next start converts
            if got != 0:
                raise ValueError(RESULTS[got])
        self._trial()
