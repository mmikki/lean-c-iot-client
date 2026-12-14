"""Records the C device in the simulation, for the replay on QEMU's
mps2-an386 (replay.c): what each device was given and what it did, one
trace for each kind of device, as each is its own build.

    python3 poc/config-reconciliation/fw/record.py OUT_DIR [BUDGET_BYTES]

The traces: the PoC's tests, each device of each test, then the
storage's power failures at every write (test_c_storage.py's scenario),
then randomised runs (chaos.py), each of their kinds up to the budget.
A device with a test's own licence verifier is left out: the replay has
the example's, on P-256.
A kind is a set of limits; those of the tests alone are named by their
values. Writes OUT_DIR/<kind>.cbor and OUT_DIR/<kind>.defines, the
build's limits.
"""

from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
os.environ["RECON_DEVICE"] = "c"

import pytest   # noqa: E402

import cdevice   # noqa: E402
import dcbor   # noqa: E402
from chaos import LIMITS, Run   # noqa: E402
from recon import NO_EDITS, Limits   # noqa: E402

KINDS = {
    "gateway": Limits(),
    "no-edits": NO_EDITS,
    "no-audit": Limits(audit_events=0),
    "batches": Limits(audit_events=200, domain_bytes=512, max_packet=1024),
    "small-audit": Limits(audit_events=2),
}
NAMES = {limits: kind for kind, limits in KINDS.items()}
CAP = 3_500_000   # a trace's bytes at most: the board's flash is 4 MB


def kind_of(limits: Limits) -> str:
    if limits not in NAMES:
        NAMES[limits] = (f"d{limits.domains}-b{limits.domain_bytes}-e{int(limits.local_edits)}"
                         f"-a{limits.audit_events}-l{limits.licence_id_bytes}-r{int(limits.reasons)}"
                         f"-p{limits.max_packet}")
        KINDS[NAMES[limits]] = limits
    return NAMES[limits]


def main(out: str, budget: int) -> None:
    from collections import defaultdict
    traces: dict[str, list] = defaultdict(list)
    sizes: dict[str, int] = defaultdict(int)
    devices: dict[str, int] = defaultdict(int)
    totals: dict[str, int] = defaultdict(int)

    def keep(recorded: list, budget: int | None = None) -> None:
        for limits, ops in recorded:
            if not ops:
                continue   # left out
            kind = kind_of(limits)
            size = len(dcbor.encode(ops))
            if (budget is not None and sizes[kind] + size > budget) or totals[kind] + size > CAP:
                continue
            traces[kind].extend(ops)
            sizes[kind] += size
            totals[kind] += size
            devices[kind] += 1

    # The tests, on the C device.
    cdevice.RECORDING = []
    if pytest.main(["-q", "-p", "no:cacheprovider", os.path.dirname(HERE)]) != 0:
        sys.exit("the tests fail")
    keep(cdevice.RECORDING)
    tests = sum(devices.values())

    # Power failing at every write of the storage scenario, done or not.
    import test_c_storage
    cdevice.RECORDING = []
    total = test_c_storage.writes()
    cdevice.RECORDING = []
    for cut in range(1, total + 1):
        for applied in (False, True):
            test_c_storage.run(cut, applied).check()
    keep(cdevice.RECORDING)

    sizes.clear()   # the randomised runs' own budget
    seed = 0
    chaos = [NAMES[limits] for limits in LIMITS]
    while seed < 1000 and min(sizes[k] for k in chaos) < budget * 0.9:
        cdevice.RECORDING = []
        Run(seed)()
        keep(cdevice.RECORDING, budget)
        seed += 1
    cdevice.RECORDING = None

    os.makedirs(out, exist_ok=True)
    for old in os.listdir(out):   # a kind an earlier run had
        if old.endswith((".cbor", ".defines")):
            os.remove(os.path.join(out, old))
    for kind, limits in KINDS.items():
        with open(os.path.join(out, f"{kind}.cbor"), "wb") as f:
            f.write(dcbor.encode(traces[kind]))
        with open(os.path.join(out, f"{kind}.defines"), "w") as f:
            f.write(";".join(d[2:] for d in cdevice.defines(limits)) + "\n")
        print(f"{kind:12} {devices[kind]:4} devices {len(traces[kind]):7} operations")
    print(f"the tests' {tests} devices, the storage's {2 * total} power failures, {seed} randomised runs")


if __name__ == "__main__":
    main(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 1 << 20)
