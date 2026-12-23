"""Fixtures for the Linux device in QEMU (api-design.md, section 36): a
whole system with systemd, iotc-ref.service as shipped, and iotc-ref, on the
device under test of boards/linux-vm/dut.toml. The broker, cloud, proxies,
link and cloud handler are the system tests' (tests/system/conftest.py).

`device` is that system. QEMU's user network has this host at 10.0.2.2,
where `link` listens, and the system knows it as broker.test. Its token,
trust anchor and options are on a disk of their own, as a factory leaves
them. scripts/linux-vm.sh builds its system's disk; IOTC_VM names another folder."""

from __future__ import annotations

import importlib.util
import os
import shutil
import socket
import subprocess
import sys
import time
from collections.abc import Iterator
from pathlib import Path

import pytest
from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding

from tiny_test_harness import Dut, Record
from update_server import UpdateServer

ROOT = Path(__file__).parents[2]
sys.path.append(str(ROOT / "tests/system"))
sys.path.append(str(ROOT / "tests/linux_vm"))
VM = Path(os.environ.get("IOTC_VM", ROOT / "build/linux-vm")).resolve()
KVM = os.access("/dev/kvm", os.R_OK | os.W_OK)
SLOW = 1 if KVM else 6  # what a time limit takes without it
GID = 900  # the group iotc: scripts/linux-vm.sh
SETTINGS_ADDR = 0  # boards/linux-vm/dut.toml


@pytest.hookimpl(tryfirst=True)
def pytest_configure(config: pytest.Config) -> None:
    if not config.option.tth_dut:
        config.option.tth_dut = str(ROOT / "boards/linux-vm/dut.toml")


# The longest, begun first, so that no part is left with one at the end.
LONG = ("test_an_installation_that_is_stuck", "test_silence_is_met", "test_a_count_that_can_not", "test_a_cloud_that_is",
        "test_a_damaged_boot_state", "test_software_that_can_not", "test_power_cuts_")  # fmt: skip


@pytest.hookimpl(trylast=True)
def pytest_collection_modifyitems(items: list[pytest.Item]) -> None:
    items.sort(key=lambda i: not i.name.startswith(LONG))


def pytest_runtestloop(session: pytest.Session) -> bool | None:
    """IOTC_TAKEN names an empty folder that parts running at the same time
    share: each takes the next test that none has (scripts/linux-tests.sh)."""
    taken = os.environ.get("IOTC_TAKEN")
    if not taken or session.config.option.collectonly or session.testsfailed:
        return None  # pytest's own loop

    def mine() -> Iterator[pytest.Item]:
        for n, item in enumerate(session.items):
            try:
                with (Path(taken) / str(n)).open("x") as f:
                    f.write(item.nodeid + "\n")
            except FileExistsError:
                continue  # another part's
            yield item

    tests = mine()
    item = next(tests, None)
    while item is not None:
        after = next(tests, None)  # pytest keeps the fixtures that this one shares
        session.config.hook.pytest_runtest_protocol(item=item, nextitem=after)
        if session.shouldfail or session.shouldstop:
            raise session.Interrupted(session.shouldfail or session.shouldstop)
        item = after
    return True


def pytest_report_header() -> str:
    return "linux-vm: " + ("KVM" if KVM else "no /dev/kvm, so emulated: several times slower")


_spec = importlib.util.spec_from_file_location("system_conftest", ROOT / "tests/system/conftest.py")
system = importlib.util.module_from_spec(_spec)
sys.modules["system_conftest"] = system
_spec.loader.exec_module(system)
# Its fixtures, which pytest finds here by name.
broker = system.broker
broker_cert = system.broker_cert
broker_trusts_device = system.broker_trusts_device
cloud = system.cloud
handler = system.handler
link = system.link
manufacturer = system.manufacturer
other_ca = system.other_ca
proxy_tls_max = system.proxy_tls_max
server_ca = system.server_ca
token = system.token


class Device:
    """The system. Its log checks are iotc-ref's log's."""

    def __init__(self, dut: Dut, settings: Path):
        self.dut, self.settings = dut, settings
        dut.flash(VM / "disk.img")
        dut.flash(settings, SETTINGS_ADDR)

    def __getattr__(self, name: str):
        for part in (self.dut.log, self.dut.adapter):
            if hasattr(part, name):
                return getattr(part, name)
        raise AttributeError(name)

    def start(self) -> Record:
        return self.dut.start()

    def clock(self, says: str) -> None:
        """What its clock says at each start from now on."""
        Path(f"{self.settings}.rtc").write_text(says)

    def stop(self) -> None:
        """Shut the system down, as its power button would."""
        assert self.dut.adapter.stop(timeout=30 * SLOW).code == 0

    def sh(self, script: str, timeout: float = 10) -> str:
        """Run a script as root in the system, on the test's shell; what it
        printed. It must succeed."""
        out = self._shell(f"{{ {script}\n}} 2>&1; echo \"<$?>\"", timeout, until=">\n")
        text, _, code = out.rstrip("\n").rpartition("<")
        assert code == "0>", f"{script}: {out}"
        return text

    def sh_last(self, script: str) -> None:
        """Run a script that the system doesn't survive."""
        self._shell(script, 10, until=None)

    def _shell(self, script: str, timeout: float, until: str | None) -> str:
        end = time.monotonic() + timeout * SLOW
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(f"{self.settings}.shell")
            s.sendall(script.encode() + b"\n")
            out = ""
            while until is not None and not out.endswith(until):
                s.settimeout(max(end - time.monotonic(), 0.01))
                data = s.recv(4096)
                assert data, f"the shell closed: {out}"
                out += data.decode()
            if until is None:
                time.sleep(0.5)
            return out

    def console(self) -> str:
        """The kernel's console since the last power-on."""
        return Path(f"{self.settings}.console").read_text(errors="replace")

    def boot_id(self) -> str:
        """Another after each start of the system."""
        return self.sh("cat /proc/sys/kernel/random/boot_id").strip()


@pytest.fixture
def more_options() -> str:
    """iotc-ref's options besides the usual ones: a module's own to replace."""
    return ""


@pytest.fixture
def more_settings() -> dict[str, str]:
    """Files on the settings' disk, besides the usual ones: the same."""
    return {}


@pytest.fixture
def device(dut, tmp_path, token, link, server_ca, more_options, more_settings) -> Iterator[Device]:
    if not (VM / "disk.img").exists():
        pytest.fail(f"{VM}/disk.img not built: scripts/linux-vm.sh")
    files = tmp_path / "settings"
    shutil.copytree(token.workdir / "objects", files / "tokens")
    (files / "softhsm2.conf").write_text(
        "directories.tokendir = /etc/iotc-ref/tokens\nobjectstore.backend = file\nlog.level = ERROR\n")
    shutil.copy(token.pin_file, files / "pin")
    anchor = x509.load_pem_x509_certificate(server_ca.cert_pem.bytes()).public_bytes(Encoding.DER)
    (files / "ca.der").write_bytes(anchor)
    # One registration a connection: a resend would be left for the next one.
    options = (f"--host broker.test --port {link.port} --ca /etc/iotc-ref/ca.der --module {token.module} "
               f"--token {token.label} --key idevid --pin-file /etc/iotc-ref/pin --register --reg-ack-timeout 60000 "
               f"--backoff-base {system.BACKOFF_BASE_MS} --backoff-max {system.BACKOFF_MAX_MS} "
               f"--backoff-refused {system.REFUSED_MS} --session-expiry 3600 --io sim "
               f"--update-socket /run/iotc-update.sock {more_options}")
    for name, text in more_settings.items():
        (files / name).parent.mkdir(parents=True, exist_ok=True)
        (files / name).write_text(text)
    (files / "options").write_text(f"SOFTHSM2_CONF=/etc/iotc-ref/softhsm2.conf\nOPTIONS={options}\n")
    for path in (files, *files.rglob("*")):
        os.chown(path, 0, GID)
        path.chmod(0o750 if path.is_dir() else 0o640)
    image = tmp_path / "dev"  # short: a socket's path beside it has at most 107 characters
    subprocess.run(["mke2fs", "-q", "-t", "ext4", "-O", "^has_journal", "-d", files, image, "8M"], check=True)
    device = Device(dut, image)
    yield device
    if device.running:
        device.stop()


@pytest.fixture
def updates() -> Iterator[UpdateServer]:
    server = UpdateServer(VM / "updates", VM / "server/updates.test.pem", VM / "server/updates.test.key")
    yield server
    server.close()
