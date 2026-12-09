"""Fixtures for the firmware tests (api-design.md, section 17): a firmware
for QEMU's mps2-an386 as the device under test, run by qemu_run.py, whose
log reaches tiny-test-harness as the Linux PAL's does.

IOTC_FW names the build directory (build/fw by default), which
scripts/firmware.sh fills.
"""

from __future__ import annotations

import os
import sys
from pathlib import Path

import pytest

from tiny_test_harness import DutProcess

ROOT = Path(__file__).parents[2]
sys.path.append(str(ROOT / "tests/system"))  # the system tests' helpers, such as dns_server
FW = Path(os.environ.get("IOTC_FW", ROOT / "build/fw"))
QEMU_RUN = Path(__file__).parent / "qemu_run.py"


def firmware(name: str) -> Path:
    path = FW / f"{name}.axf"
    if not path.exists():
        pytest.fail(f"{path} not built: scripts/firmware.sh")
    return path


class Firmware(DutProcess):
    """A firmware in QEMU. Lines that aren't log records, such as the
    board's own, are kept as text (log_contract=False)."""

    def __init__(self, journal, name: str, *qemu_options: str):
        super().__init__(journal, [sys.executable, "-I", QEMU_RUN, firmware(name), *qemu_options],
                         name="device", log_contract=False)  # fmt: skip


@pytest.fixture
def boot(journal) -> Firmware:
    with Firmware(journal, "boot") as process:
        yield process
