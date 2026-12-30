#!/usr/bin/env python3
"""The unit tests' coverage of the client's own code (TEST-1), from the cov
preset's build, after its tests ran: lines executed, and branch outcomes
taken at least once, for each source file under src/ and pal/linux/, and
the reference applications' commands, which read what the cloud sends.

Each file has a floor in scripts/coverage_floors.txt; the run fails if a
file falls below its floor, or if a file has none. A floor is raised by
hand when tests are added, so coverage can't slip unnoticed.

    python3 -I scripts/coverage.py build/cov
    python3 -I scripts/coverage.py build/cov --report   # the figures only

Only the MQTT 5 build is measured: branches only the MQTT 3.1.1 build
compiles count as not taken.
"""

from __future__ import annotations

import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
FLOORS = ROOT / "scripts/coverage_floors.txt"
OURS = ("src/", "pal/linux/", "pal/common/", "app/ref_commands.c", "app/ref_io.c", "app/ref_limit.c", "app/ref_maint.c",
        "app/ref_monitor.c", "app/ref_fetch.c", "app/ref_modem.c", "app/update_rules.c", "app/linux/ref_update.c", "app/linux/ref_site.c",
        "app/linux/small_file.c")


def measure(build: Path) -> dict[str, tuple[float, float]]:
    """File -> (lines %, branches taken %)."""
    found: dict[str, tuple[float, float]] = {}
    for data in sorted(build.glob("CMakeFiles/*.dir/**/*.gcda")):
        out = subprocess.run(
            ["gcov", "-b", "-c", "-n", str(data.with_suffix(".o"))],
            cwd=build, capture_output=True, text=True, check=True,
        ).stdout
        for block in out.split("\n\n"):
            name = re.search(r"File '(.+)'", block)
            lines = re.search(r"Lines executed:([\d.]+)%", block)
            if not name or not lines:
                continue
            path = Path(name.group(1)).resolve()
            try:
                rel = path.relative_to(ROOT).as_posix()
            except ValueError:
                continue
            if not rel.startswith(OURS) or not rel.endswith(".c"):
                continue
            taken = re.search(r"Taken at least once:([\d.]+)%", block)
            found[rel] = (float(lines.group(1)), float(taken.group(1)) if taken else 100.0)
    return found


def floors() -> dict[str, tuple[float, float]]:
    table = {}
    for line in FLOORS.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            name, lines, branches = line.split()
            table[name] = (float(lines), float(branches))
    return table


def main() -> int:
    build = Path(sys.argv[1]).resolve()
    report_only = "--report" in sys.argv[2:]
    found = measure(build)
    if not found:
        print(f"no coverage data in {build}: build the cov preset and run its tests first")
        return 1
    want = floors()
    bad = []
    print(f"{'file':34} {'lines %':>8} {'branches %':>11}  floor")
    for name, (lines, branches) in sorted(found.items()):
        floor = want.get(name)
        mark = ""
        if floor is None:
            mark = "  no floor"
            bad.append(name)
        elif lines < floor[0] or branches < floor[1]:
            mark = f"  BELOW {floor[0]:g} / {floor[1]:g}"
            bad.append(name)
        print(f"{name:34} {lines:8.2f} {branches:11.2f}{mark}")
    for name in sorted(set(want) - set(found)):
        print(f"{name:34} {'':8} {'':11}  no data: tested at all?")
        bad.append(name)
    if bad and not report_only:
        print(f"\nbelow the floor, or without one: {', '.join(bad)} ({FLOORS.relative_to(ROOT)})")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
