"""Fixtures for the firmware tests (api-design.md, section 17): a firmware
for QEMU's mps2-an386 as the device under test, run by qemu_run.py, whose
log reaches tiny-test-harness as the Linux PAL's does.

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
import sys
import time
from pathlib import Path

import pytest
from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding, load_pem_private_key

from tiny_test_harness import DutProcess, Record

ROOT = Path(__file__).parents[2]
sys.path.append(str(ROOT / "tests/system"))  # the system tests' helpers, such as dns_server
FW = Path(os.environ.get("IOTC_FW", ROOT / "build/fw"))
QEMU_RUN = Path(__file__).parent / "qemu_run.py"

# The system tests' fixtures, under a name of their own: this directory's
# conftest is "conftest" too.
_spec = importlib.util.spec_from_file_location("system_conftest", ROOT / "tests/system/conftest.py")
system = importlib.util.module_from_spec(_spec)
sys.modules["system_conftest"] = system
_spec.loader.exec_module(system)
from system_conftest import (  # noqa: E402,F401  fixtures, found by name
    broker, broker_cert, broker_trusts_device, cloud, handler, link, manufacturer, mqtt_proxy, other_ca,
    proxy_tls_max, server_ca,
)  # fmt: skip

import area  # noqa: E402
from dns_server import DnsServer  # noqa: E402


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


# The reference firmware's settings area (app/freertos/iotc_ref_fw.c), by
# the names of iotc-ref's options.
TAGS = {name: area.FIRST_OWN + n for n, name in enumerate((
    "host", "port", "ca", "token", "key", "pin", "client_id", "keep_alive", "clean", "session_expiry",
    "publish_every", "qos", "backoff_base", "backoff_max", "backoff_refused", "dns_timeout", "dns_tries",
    "model", "register", "reg_ack_timeout", "unix_time",
))}  # fmt: skip
PIN = "4321"


class Device(Firmware):
    """The reference firmware. start() takes settings by name, over the
    fixture's own, and has QEMU load the areas."""

    def __init__(self, journal, tmp_path: Path, settings: dict, token: list):
        self.tmp_path, self.settings = tmp_path, settings
        self.token = area.loader(tmp_path / "token.area", area.TOKEN_MAGIC, area.TOKEN_ADDR, token)
        super().__init__(journal, "iotc_ref")
        self.base = list(self.command)

    def start(self, **settings: str | int | bytes) -> Record:
        items = {area.SEED: secrets.token_bytes(32)}
        items.update({TAGS[k]: v for k, v in {**self.settings, **settings}.items()})
        loaded = area.loader(self.tmp_path / "settings.area", area.SETTINGS_MAGIC, area.SETTINGS_ADDR, items)
        self.command = [*self.base, *loaded, *self.token]
        return super().start()

    def wait_connected(self, timeout: float = 20) -> None:
        self.wait_for_log("conn.state", state="connected", timeout=timeout)


@pytest.fixture
def dns(journal) -> DnsServer:
    """The device's DNS server, at QEMU's gateway: broker.test is this host."""
    with DnsServer(journal, {"broker.test": "10.0.2.2"}, port=53) as server:
        yield server


@pytest.fixture
def device(journal, tmp_path, manufacturer, server_ca, link, dns) -> Device:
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
    with Device(journal, tmp_path, settings, token) as process:
        yield process
