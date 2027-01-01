"""Fixtures for the firmware tests (api-design.md, section 17): a firmware
on the device under test that tiny-test-harness's `dut` fixture gives. By
default that is QEMU's mps2-an386 (boards/mps2-an386/dut.toml), run by
qemu_run.py, whose log reaches the harness as the Linux PAL's does;
--tth-dut or TTH_DUT names another. The firmware and its areas are flashed
to it: QEMU loads them at each start.

The reference firmware's tests (test_ref.py) take the system tests'
broker, cloud, MQTT proxy, link and cloud handler (tests/system/conftest.py)
as they are. What differs is the device:
- `device` is the reference firmware (app/freertos) in QEMU. QEMU's user
  network puts this host at 10.0.2.2, where `link` listens.
- Its token is an area QEMU loads, as a factory leaves it: the key is made
  here, and the manufacturer's CA issues its IDevID.
- It finds the broker as broker.test, the name in the broker's
  certificate, at its own DNS server on port 53, `dns`.

IOTC_FW names the build directory (build/fw by default), which
scripts/firmware.sh fills.
"""

from __future__ import annotations

import importlib.util
import os
import secrets
import ssl
import sys
import time
from collections.abc import Iterator
from pathlib import Path

import pytest
from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding, load_pem_private_key

from tiny_test_harness import Dut, Record

ROOT = Path(__file__).parents[2]
sys.path.append(str(ROOT / "tests/system"))  # the system tests' helpers, such as dns_server
FW = Path(os.environ.get("IOTC_FW", ROOT / "build/fw")).resolve()
QEMU = ROOT / "boards/mps2-an386/dut.toml"


@pytest.hookimpl(tryfirst=True)
def pytest_configure(config: pytest.Config) -> None:
    """QEMU, unless --tth-dut or TTH_DUT names another DUT. Before the
    harness's plugin reads the option."""
    if not config.option.tth_dut:
        config.option.tth_dut = str(QEMU)

# The system tests' fixtures, under a name of their own: this directory's
# conftest is "conftest" too.
_spec = importlib.util.spec_from_file_location("system_conftest", ROOT / "tests/system/conftest.py")
system = importlib.util.module_from_spec(_spec)
sys.modules["system_conftest"] = system
_spec.loader.exec_module(system)
from system_conftest import (  # noqa: E402,F401  fixtures, found by name
    broker, broker_cert, broker_checks_revocation, broker_trusts_device, cloud, handler, link, manufacturer,
    mqtt_proxy, other_ca, policy, proxy_cert, proxy_tls_max, server_ca,
    # What the system tests' modules take from their conftest, for those
    # imported here (test_hostile.py's test_hostile_server).
    BACKOFF_MAX_MS, COMMAND, REPLY, SERIAL, V311, ping, pong,
)  # fmt: skip

import area  # noqa: E402
from dns_server import DnsServer  # noqa: E402
from lan import Lan  # noqa: E402


def firmware(name: str) -> Path:
    path = FW / f"{name}.axf"
    if not path.exists():
        pytest.fail(f"{path} not built: scripts/firmware.sh")
    return path


class Firmware:
    """A firmware flashed to the DUT. Its log checks, such as wait_for_log(),
    are the DUT's log's; the others, such as stop() and wait_for_exit(), its
    adapter's. The `dut` fixture closes it."""

    needs: set[str] = set()   # what the running test says it needs

    def __init__(self, dut: Dut, name: str):
        self.dut = dut
        dut.flash(firmware(name))

    def __getattr__(self, name: str):
        for part in (self.dut.log, self.dut.adapter):
            if hasattr(part, name):
                return getattr(part, name)
        raise AttributeError(name)

    def start(self) -> Record:
        return self.dut.start()

    def power_off(self):
        return self.dut.power_off()

    def power_on(self):
        return self.dut.power_on()

    def flash_area(self, path: Path, magic: bytes, address: int, items: area.Items) -> Record:
        """Write an area (area.py) and flash it at its address. A test whose
        flash is a host file must say so, or it would fail on a board."""
        tags = {tag for tag, *_ in (items.items() if isinstance(items, dict) else items)}
        if magic == area.SETTINGS_MAGIC and tags & HOST_FILES:
            assert "host-flash" in self.needs, 'mark it needs("host-flash"): its flash is a file on this host'
        return self.dut.flash(area.write(path, magic, items), address)


@pytest.fixture
def boot(dut) -> Firmware:
    return Firmware(dut, "boot")


# The reference firmware's settings area (app/freertos/iotc_ref_fw.c), by
# the names of iotc-ref's options.
TAGS = {name: area.FIRST_OWN + n for n, name in enumerate((
    "host", "port", "ca", "token", "key", "pin", "client_id", "keep_alive", "clean", "session_expiry",
    "publish_every", "qos", "backoff_base", "backoff_max", "backoff_refused", "dns_timeout", "dns_tries",
    "model", "register", "reg_ack_timeout", "unix_time", "flash_file", "flash_cut", "io",
    "io_fail_every", "watchdog", "hang", "flash_fail", "monitor_check", "monitor_restart", "monitor_longest",
    "trial", "chip_cut", "fetch_limit", "health", "server_name",
    "orders_every",
))}  # fmt: skip
TAGS |= {"boot_worn": 13, "boot_cut": 14, "chip_file": 15}  # the boot loader's (firmware/bootloader/main.c)
PIN = "4321"
HOST_FILES = {TAGS["flash_file"], TAGS["chip_file"]}  # flash that is a file on this host


def pytest_runtest_setup(item: pytest.Item) -> None:
    Firmware.needs = {name for mark in item.iter_markers("needs") for name in mark.args}


class Device(Firmware):
    """The reference firmware, with its token flashed. start() takes
    settings by name, over the fixture's own, and flashes them first."""

    def __init__(self, dut: Dut, tmp_path: Path, settings: dict, token: list):
        super().__init__(dut, "iotc_ref")
        self.tmp_path, self.settings = tmp_path, settings
        self.flash_area(tmp_path / "token.area", area.TOKEN_MAGIC, area.TOKEN_ADDR, token)

    # Resets the test expects, of the firmware by itself. More would be a
    # fault that the watchdog's reset hides; fewer, a reset that never came.
    # A test that ends or cuts the power after one waits for its start first.
    expected_restarts = 0
    # Starts the test asks for that end before the application says
    # app.started: refused settings, nothing to start, a power cut.
    expected_unstarted = 0

    def check_starts(self) -> None:
        starts = len(self.dut.log.log_events("app.started"))
        journal = self.dut.log.journal   # the tests' before this one too
        asked = len([r for r in journal.records() if r.test_id == journal.test_id and r.type == "dut.started"])
        assert starts == asked + self.expected_restarts - self.expected_unstarted, (
            f"the firmware started {starts} times: asked to {asked}, {self.expected_restarts} resets expected, "
            f"and {self.expected_unstarted} starts that end early")

    def start(self, **settings: str | int | bytes | list[bytes]) -> Record:
        items = [(area.SEED, secrets.token_bytes(32))]
        for k, v in {**self.settings, **settings}.items():  # a list: the setting repeated, such as "ca"
            items += [(TAGS[k], one) for one in (v if isinstance(v, list) else [v])]
        self.flash_area(self.tmp_path / "settings.area", area.SETTINGS_MAGIC, area.SETTINGS_ADDR, items)
        return super().start()

    def wait_connected(self, timeout: float = 20) -> None:
        self.wait_for_log("conn.state", state="connected", timeout=timeout)


@pytest.fixture
def dns(journal) -> DnsServer:
    """The device's DNS server, at QEMU's gateway: broker.test is this host."""
    with DnsServer(journal, {"broker.test": "10.0.2.2"}, port=53) as server:
        yield server


@pytest.fixture
def device(dut, tmp_path, manufacturer, server_ca, link, dns) -> Iterator[Device]:
    idevid = manufacturer.idevid_ca.issue_idevid(system.SERIAL)
    chain = x509.load_pem_x509_certificates(idevid.chain_pem)
    scalar = load_pem_private_key(idevid.key_pem, None).private_numbers().private_value.to_bytes(32, "big")
    token = [(area.TOKEN_LABEL, "device"), (area.TOKEN_PIN, PIN),
             (area.TOKEN_KEY, area.token_object("idevid", scalar)),
             (area.TOKEN_CERT, area.token_object("idevid", chain[0].public_bytes(Encoding.DER)))]
    # Its CA certificates, without the root, as SoftToken.provision_idevid() leaves them.
    token += [(area.TOKEN_CERT, area.token_object("idevid-ca" if n == 1 else f"idevid-ca-{n}",
                                                  cert.public_bytes(Encoding.DER)))
              for n, cert in enumerate(chain[1:-1], start=1)]  # fmt: skip
    anchor = x509.load_pem_x509_certificate(server_ca.cert_pem.bytes()).public_bytes(Encoding.DER)
    settings = {
        "host": "broker.test", "port": link.port, "ca": anchor, "token": "device", "key": "idevid", "pin": PIN,
        "backoff_base": system.BACKOFF_BASE_MS, "backoff_max": system.BACKOFF_MAX_MS,
        "backoff_refused": system.REFUSED_MS, "session_expiry": 3600, "unix_time": int(time.time()),
    }  # fmt: skip
    device = Device(dut, tmp_path, settings, token)
    yield device
    device.check_starts()


@pytest.fixture
def lan(tmp_path, monkeypatch) -> Lan:
    """QEMU's network, before the device starts: mark the test needs("cable")."""
    assert "cable" in Firmware.needs, 'mark it needs("cable")'
    path = tmp_path / "lan"
    monkeypatch.setenv("QEMU_LAN", str(path))
    return Lan(path)


@pytest.fixture
def pieces(broker, server_ca, other_ca):
    """The cloud's part of a download. It trusts either CA, as `cloud` does."""
    from pieces import Pieces

    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
    server_ca.configure_trust(context)
    other_ca.configure_trust(context)
    context.check_hostname = False
    server_ca.issue_cert("cloud", common_name="cloud").configure_cert(context)
    with Pieces(broker.port, context) as service:
        yield service


@pytest.fixture
def updatable(device, handler, cloud, journal, tmp_path, pieces, link):
    """A device as it left the factory, with a boot loader and 1.0.0 in place A."""
    from updatable import Updatable

    return Updatable(device, handler, cloud, journal, tmp_path, pieces)
