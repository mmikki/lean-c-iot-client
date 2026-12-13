"""Phase 1's measurements: each message's size, with 128-bit and 256-bit
hashes, through the happy paths; and the checker's size in lines.

    python3 poc/config-reconciliation/measure.py
"""

from __future__ import annotations

import inspect
import os
import sys

sys.path.insert(0, os.path.dirname(__file__))

import dcbor   # noqa: E402
import recon   # noqa: E402
from sim import DEFAULTS, World   # noqa: E402


def happy_paths(world: World) -> None:
    world.manufacture("SN-1")
    world.connect("SN-1")                                      # the full state report
    world.manufacture("SN-2", write=False)
    world.connect("SN-2")                                      # four changes from the empty domain
    world.desire("SN-1", "telemetry", {"enabled": True, "interval_s": 10})
    world.edit("SN-1", "mqtt", {**DEFAULTS["mqtt"][1], "keep_alive_s": 30})   # state, audit, fetch, content
    world.resolve("SN-1", "mqtt", "adopt")


def sizes(hash_len: int) -> dict[str, tuple[int, int]]:
    recon.HASH_LEN = hash_len   # h() reads it at each call
    world = World()
    happy_paths(world)
    world.check()
    return {k: (min(v), max(v)) for k, v in sorted(world.sizes.items())}


def checker_lines() -> int:
    src = "".join(inspect.getsource(f) for f in (dcbor._arg, dcbor._item, dcbor.decode))
    return sum(1 for line in src.splitlines() if line.strip() and not line.strip().startswith(("#", '"""')))


if __name__ == "__main__":
    a, b = sizes(16), sizes(32)
    print(f"{'message':<16}{'128-bit hash':>16}{'256-bit hash':>16}   (bytes, smallest-largest)")
    for k in a:
        fmt = lambda r: f"{r[0]}-{r[1]}" if r[0] != r[1] else str(r[0])   # noqa: E731
        print(f"{k:<16}{fmt(a[k]):>16}{fmt(b[k]):>16}")
    content = {d: len(dcbor.encode(v)) for d, (_, v) in DEFAULTS.items()}
    print("default contents:", ", ".join(f"{d} {n} B" for d, n in content.items()))
    print(f"the checker (decode): {checker_lines()} lines of Python")
