"""Check the health reports that test_health.c made against the contract's
schema (HLT-1, HLT-7): one JSON object a line, at most 1,200 bytes.

    python3 tests/unit/check_health_reports.py REPORTS.jsonl
"""
import json
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "api"))
import check_api  # noqa: E402


def main() -> int:
    validator = check_api.payload_validator("health.schema.json")
    lines = pathlib.Path(sys.argv[1]).read_text(encoding="utf-8").splitlines()
    problems = 0
    for line in sorted(set(lines)):
        for error in validator.iter_errors(json.loads(line)):
            print(f"{line}\n  {error.json_path}: {error.message}")
            problems += 1
        if len(line.encode()) > 1200:
            print(f"{line}\n  {len(line.encode())} bytes")
            problems += 1
        if problems > 10:
            break
    print(f"{len(lines)} reports, {problems} problems")
    return 1 if problems or not lines else 0


if __name__ == "__main__":
    sys.exit(main())
