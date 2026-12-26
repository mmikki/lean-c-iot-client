"""The device's key in a TPM, through the kernel, as on a Raspberry Pi
(api-design.md, section 45). The TPM is swtpm, beside QEMU (vm_run.py), and
loses its power with the device: a TPM counts that as a wrong PIN."""

from __future__ import annotations

import os
import secrets
import shutil
import subprocess
import time
from collections.abc import Iterator
from pathlib import Path
from types import SimpleNamespace

import pytest
from conftest import SLOW
from system_conftest import SERIAL, logged
from test_vm import registered

from tiny_test_harness.tpm import TpmToken

LIMITS = (1000, 10)      # failures until it is locked, and the seconds after which it forgets one
PIN_LOCKED = 0xA4        # CKR_PIN_LOCKED
CUTS = 10


def made(token: TpmToken, manufacturer, serial: str, limits: tuple[int, int]) -> SimpleNamespace:
    """A device's TPM as its factory should leave it (docs/maintenance-guide.md,
    section 2)."""

    def tool(*command: str) -> None:
        subprocess.run(command, env={**os.environ, **token.env}, check=True, capture_output=True, timeout=30)

    idevid = token.provision_idevid(manufacturer.idevid_ca, serial)
    pin = secrets.token_hex(16)
    token.journal.add_secret(pin, "token PIN")
    tool("tpm2_ptool", "changepin", "--user=user", f"--label={token.label}", f"--old={token.pin}", f"--new={pin}",
         f"--path={token.store}")  # fmt: skip
    token.pin_file.write_text(pin)
    tries, forgets_s = limits
    tool("tpm2_dictionarylockout", "--setup-parameters", f"--max-tries={tries}", f"--recovery-time={forgets_s}",
         "--lockout-recovery-time=86400")  # fmt: skip
    tool("tpm2_dictionarylockout", "--clear-lockout")
    tool("tpm2_changeauth", "-c", "lockout", secrets.token_hex(16))
    tool("tpm2_shutdown", "--clear")
    token.close()  # its power
    return SimpleNamespace(token=token, idevid=idevid)


@pytest.fixture
def limits() -> tuple[int, int]:
    return LIMITS


@pytest.fixture
def factory(journal, tmp_path, manufacturer, limits) -> Iterator[SimpleNamespace]:
    with TpmToken(journal, tmp_path / "token") as token:
        yield made(token, manufacturer, SERIAL, limits)


def test_registers_with_its_key_in_the_tpm(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    assert registered(device, handler, journal, mark)["serial"] == SERIAL
    # It is the kernel's TPM, which only its group may use, and the program isn't root.
    assert device.sh("stat -c '%F %a %G' /dev/tpmrm0").strip() == "character special file 660 tss"
    process = "/proc/$(systemctl show -P MainPID iotc-ref)"
    assert device.sh(f"stat -c %U {process}").strip() == "iotc"
    assert "/dev/tpmrm0" in device.sh(f"readlink {process}/fd/*")
    device.stop()


def test_power_cuts_and_a_crash_never_lock_the_key(device, link, handler, cloud, journal):
    """With the emulated TPM's own limits, three are enough."""
    for _ in range(CUTS):
        mark = journal.last_seq
        device.start()
        registered(device, handler, journal, mark)
        device.power_off()
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    mark = journal.last_seq
    device.sh_last("echo 1 > /proc/sys/kernel/sysrq; echo c > /proc/sysrq-trigger")
    registered(device, handler, journal, mark, timeout=90)


# A failure is forgotten after longer than two starts take, or it isn't locked at the third.
@pytest.mark.parametrize("limits", [(2, 40 * SLOW)], ids=["2 failures"])
def test_a_locked_tpm_is_reported_and_heals_by_itself(device, link, handler, cloud, journal):
    for _ in range(2):
        mark = journal.last_seq
        device.start()
        registered(device, handler, journal, mark)
        device.power_off()
    mark = journal.last_seq
    device.start()
    logged(journal, "identity.failed", mark, timeout=60 * SLOW, check="login", error=PIN_LOCKED)
    registered(device, handler, journal, mark, timeout=90)


@pytest.mark.parametrize(("chip", "check"), [("another device's", "login"), ("none", "token_library")])
def test_without_its_own_tpm_the_disk_is_worth_nothing(chip, check, device, link, journal, tmp_path, manufacturer):
    memory = Path(f"{device.settings}.tpm")
    shutil.rmtree(memory)
    if chip != "none":
        with TpmToken(journal, tmp_path / "other", name="other-token") as other:
            made(other, manufacturer, "SN-0002", LIMITS)
            shutil.copytree(other.workdir / "tpm-state", memory)
    mark = journal.last_seq
    device.start()
    logged(journal, "identity.failed", mark, timeout=60 * SLOW, check=check)
    time.sleep(6 * SLOW)  # systemd has started it again
    assert not link.attempts()


# TPM2_Clear, which erases every key, with an empty password for the lockout hierarchy (TPM 2.0, part 3).
CLEAR = bytes.fromhex("8002 0000001b 00000126 4000000a 00000009 40000009 0000 00 0000")
AUTH_FAIL = "98e"  # TPM_RC_AUTH_FAIL, for the first session


def test_root_on_the_device_can_not_erase_the_identity(device, link, handler, cloud, journal):
    mark = journal.last_seq
    device.start()
    registered(device, handler, journal, mark)
    octal = "".join(f"\\{b:03o}" for b in CLEAR)
    answer = device.sh(f"exec 3<>/dev/tpmrm0; printf '{octal}' >&3; dd bs=64 count=1 status=none <&3 | od -An -tx1")
    assert "".join(answer.split())[12:].lstrip("0") == AUTH_FAIL, answer
    mark = journal.last_seq
    device.sh("systemctl restart iotc-ref", timeout=30)
    registered(device, handler, journal, mark)
