#!/usr/bin/env python3
"""MISRA C:2012 where it is practical (CODE-2; docs/api-design.md, section 50):
cppcheck's MISRA checks on src/, pal/ and include/, less exceptions.txt.

    scripts/podman.sh python3 scripts/misra/check.py build/gcc build/fw

Each argument is a configured build, whose compile_commands.json names the
files. Fails on a finding with no exception, on an exception that nothing
needs, on a name that the checker doesn't know, and when it no longer finds
what planted.c breaks. The rules' text isn't free to copy, so a finding has
only its number.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent
OURS = re.compile(r"(src|pal|include)/")
NOT_OURS = re.compile(r"src/tls/config/")  # Mbed TLS's settings, in its own form
PREFIX = "misra-c2012-"
JOBS = max(2, (os.cpu_count() or 2) // 2)
Finding = tuple[str, str, int]  # rule, file, line


def cppcheck(*arguments: str) -> list[tuple[str, str, int, str]]:
    """What cppcheck and its MISRA checks say: id, file, line, message."""
    result = subprocess.run(
        ["cppcheck", "-q", "--enable=style", "--addon=misra", "--library=posix", "--error-exitcode=0",
         "--suppress=normalCheckLevelMaxBranches", "--template={id}|{file}|{line}|{message}", "--template-location=",
         *arguments],
        capture_output=True, text=True, cwd=ROOT,
    )  # fmt: skip
    said = []
    for line in (result.stdout + result.stderr).splitlines():
        parts = line.split("|", 3)
        if len(parts) != 4:
            sys.exit(f"cppcheck said something unexpected: {line}")
        said.append((parts[0], os.path.relpath(ROOT / parts[1], ROOT), int(parts[2]), parts[3]))
    if result.returncode != 0:
        sys.exit(f"cppcheck failed with code {result.returncode}")
    return said


def findings(said: list[tuple[str, str, int, str]]) -> set[Finding]:
    """The MISRA findings in our files. Without the types and names it needs,
    the checker misses some, so that it says so is an error."""
    unsure = [s for s in said if s[0] in ("misra-config", "internalError", "syntaxError")]
    if unsure:
        for _, file, line, message in unsure:
            print(f"{file}:{line}: {message}")
        sys.exit("the MISRA checker couldn't see everything: a header is missing, or a name in posix.h")
    return {(i.removeprefix(PREFIX), file, line) for i, file, line, _ in said if i.startswith(PREFIX)}


def check_build(build: Path) -> set[Finding]:
    entries = {}
    for entry in json.loads((build / "compile_commands.json").read_text()):
        file = os.path.relpath(entry["file"], ROOT)
        if OURS.match(file) and not NOT_OURS.match(file):
            # cppcheck doesn't look in -isystem's folders.
            entries[file] = {**entry, "command": re.sub(r"-isystem\s+", "-I", entry["command"])}
    if not entries:
        sys.exit(f"{build} has none of our files")
    project = build / "misra.json"
    project.write_text(json.dumps(list(entries.values())))
    posix = [f"--include={HERE / 'posix.h'}"] if any(f.startswith("pal/linux/") for f in entries) else []
    # Several files at once need a folder, or rules about more than one file
    # aren't checked. A new one each time, so that nothing old is believed.
    with tempfile.TemporaryDirectory() as folder:
        found = findings(cppcheck(f"--project={project}", f"--cppcheck-build-dir={folder}", "-j", str(JOBS), *posix))
    return {f for f in found if OURS.match(f[1]) and not NOT_OURS.match(f[1])}


def planted() -> None:
    file = HERE / "planted.c"
    found = {(rule, line) for rule, _, line in findings(cppcheck(str(file)))}
    marked = [
        (mark[1], number)
        for number, line in enumerate(file.read_text().splitlines(), 1)
        if (mark := re.search(r"/\* (\d+\.\d+) \*/", line))
    ]
    missed = [f"{rule} on line {line}" for rule, line in marked if (rule, line) not in found]
    if missed or not marked:
        sys.exit(f"the checker no longer finds what planted.c breaks: {', '.join(missed) or 'nothing is marked'}")


def exceptions() -> list[tuple[str, str]]:
    listed = []
    for line in (HERE / "exceptions.txt").read_text().splitlines():
        if line and not line.startswith("#"):
            rule, place, _reason = line.split(None, 2)  # an exception without a reason is an error
            listed.append((rule, place))
    return listed


def excepts(exception: tuple[str, str], finding: Finding) -> bool:
    rule, place = exception
    if rule != finding[0]:
        return False
    if place.startswith("calls:"):
        code = (ROOT / finding[1]).read_text().splitlines()[finding[2] - 1]
        names = "|".join(map(re.escape, place.removeprefix("calls:").split(",")))
        return re.match(rf"(?:.*[;{{}})]\s*)?\s*(?:{names})\(", code) is not None
    return place in ("*", finding[1])


def main() -> None:
    builds = [Path(argument).resolve() for argument in sys.argv[1:]]
    if not builds:
        sys.exit(__doc__)
    with ThreadPoolExecutor() as pool:
        plants = pool.submit(planted)
        found = set().union(*pool.map(check_build, builds))
        plants.result()
    listed = exceptions()
    failed = False
    for rule, file, line in sorted(found, key=lambda f: (f[1], f[2])):
        if not any(excepts(e, (rule, file, line)) for e in listed):
            print(f"{file}:{line}: MISRA C:2012 rule {rule}")
            failed = True
    for exception in listed:
        if not any(excepts(exception, f) for f in found):
            print(f"exceptions.txt: nothing needs {exception[0]} {exception[1]} any more")
            failed = True
    if failed:
        sys.exit("change the code, or add an exception with its reason to scripts/misra/exceptions.txt")
    print(f"MISRA: {len(found)} findings, each with an exception")


if __name__ == "__main__":
    main()
