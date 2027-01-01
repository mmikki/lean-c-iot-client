"""The CAs in the firmware's signed image (docs/api-design.md, section 67): only
those count, an update changes them, and a wrong list goes back by itself.

The build makes three CAs, and the firmware with the first two
(iotc_ref_two), with the second alone, and with another. Here the broker has
a certificate of the first ("valid") or the second ("untrusted", to the
system tests' fixtures)."""

from __future__ import annotations

import subprocess
import sys

import pytest
import trustme
from conftest import FW, ROOT, firmware
from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding
from system_conftest import SERVER_NAMES
from test_update_trial import back
from tiny_test_harness.mqtt import Mosquitto
from updatable import Updatable

TRUSTED_BY = {"first": "valid", "second": "untrusted"}


def ca(name: str) -> trustme.CA:
    return trustme.CA.from_pem((FW / f"cas/{name}.pem").read_bytes(), (FW / f"cas/{name}-key.pem").read_bytes())


def der(ca: trustme.CA) -> bytes:
    return x509.load_pem_x509_certificate(ca.cert_pem.bytes()).public_bytes(Encoding.DER)


@pytest.fixture(scope="session")
def server_ca() -> trustme.CA:
    return ca("first")


@pytest.fixture(scope="session")
def other_ca() -> trustme.CA:
    return ca("second")


def with_image(device, name: str):
    device.dut.flash(firmware(name))
    return device


@pytest.mark.parametrize("broker_cert", TRUSTED_BY.values(), ids=TRUSTED_BY, indirect=True)
def test_a_server_of_either_ca_in_the_image_is_trusted(device, link, broker):
    with_image(device, "iotc_ref_two").start(ca=[])   # and none in its settings
    device.wait_connected()
    device.expect_no_log("app.cas_ignored", duration=0.1)


def test_a_ca_in_the_settings_counts_no_more(device, link, broker, server_ca):
    """Not even with the broker's own there: who writes the settings chooses no CA."""
    with_image(device, "iotc_ref_second").start(ca=der(server_ca))
    device.wait_for_log("app.cas_ignored", level="warn", ignored=1, image=1, timeout=20)
    device.wait_for_log("conn.failed", reason="tls_verify", timeout=20)
    device.expect_no_log("mqtt.connect_sent", duration=0.5)


@pytest.fixture
def stolen(journal, tmp_path, manufacturer, server_ca):
    """A false cloud: the first CA's key is stolen, and it signs this broker."""
    workdir = tmp_path / "stolen"
    workdir.mkdir()
    server_ca.issue_cert(*SERVER_NAMES).private_key_and_cert_chain_pem.write_to_path(workdir / "both.pem")
    (workdir / "ca.pem").write_bytes(manufacturer.root.cert_pem)
    with Mosquitto(journal, workdir, certfile=workdir / "both.pem", keyfile=workdir / "both.pem",
                   cafile=workdir / "ca.pem", name="stolen") as broker:  # fmt: skip
        broker.start()
        yield broker


def updatable_with(name, device, handler, cloud, journal, tmp_path, pieces):
    return Updatable(device, handler, cloud, journal, tmp_path, pieces, name=name)


@pytest.mark.needs("host-flash")
@pytest.mark.parametrize("name", ["iotc_ref", "iotc_ref_two"], ids=["from its settings", "from its image"])
@pytest.mark.parametrize("broker_cert", ["untrusted"], ids=["second"], indirect=True)
def test_an_update_drops_a_stolen_ca(name, device, handler, cloud, journal, tmp_path, pieces, link, stolen,
                                     server_ca, other_ca):  # fmt: skip
    """The cloud has changed to the second CA. Until the update, the device
    believes the false cloud too; after it, never, whatever its settings say."""
    settings = {"ca": [der(server_ca), der(other_ca)] if name == "iotc_ref" else []}
    updatable = updatable_with(name, device, handler, cloud, journal, tmp_path, pieces)
    updatable.begin(port=stolen.port, **settings)
    device.wait_connected()
    device.power_off()

    updatable.start(**settings)
    updatable.offer("1.1.0", name="iotc_ref_second", counter=1)
    updatable.update("1.1.0")
    device.power_off()

    updatable.begin(port=stolen.port, **settings)
    device.wait_for_log("conn.failed", reason="tls_verify", timeout=20)
    device.expect_no_log("mqtt.connect_sent", duration=0.5)
    device.power_off()
    assert updatable.start(**settings)["version"] == "1.1.0"


@pytest.mark.needs("host-flash")
def test_an_update_whose_cas_do_not_fit_the_cloud_goes_back(device, handler, cloud, journal, tmp_path, pieces, link):
    updatable = updatable_with("iotc_ref_two", device, handler, cloud, journal, tmp_path, pieces)
    updatable.start(ca=[], trial=8)
    updatable.offer("1.1.0", name="iotc_ref_other")
    device.expected_restarts += 2
    updatable.order("1.1.0")
    back(updatable)


def make(tmp_path, *paths) -> subprocess.CompletedProcess:
    return subprocess.run([sys.executable, str(ROOT / "firmware/make_cas.py"), str(tmp_path / "cas.c"), *map(str, paths)],
                          capture_output=True, text=True, timeout=30, check=False)  # fmt: skip


def test_the_build_takes_pem_and_der(tmp_path, server_ca, other_ca):
    (tmp_path / "first.der").write_bytes(der(server_ca))
    other_ca.cert_pem.write_to_path(tmp_path / "second.pem")
    assert make(tmp_path, tmp_path / "first.der", tmp_path / "second.pem").returncode == 0
    text = (tmp_path / "cas.c").read_text()
    for one in (server_ca, other_ca):
        assert ", ".join(map(str, der(one))) in text
    assert "fw_cas_count = 2;" in text


@pytest.mark.parametrize("fault", ["no certificate", "not a CA", "twice", "five"])
def test_the_build_refuses_a_wrong_list(fault, tmp_path, server_ca):
    first = tmp_path / "first.pem"
    server_ca.cert_pem.write_to_path(first)
    paths, says = [first], ""
    if fault == "no certificate":
        (tmp_path / "bad.pem").write_bytes(b"nothing")
        paths, says = [first, tmp_path / "bad.pem"], "no certificate"
    elif fault == "not a CA":
        server_ca.issue_cert("broker.test").cert_chain_pems[0].write_to_path(tmp_path / "leaf.pem")
        paths, says = [tmp_path / "leaf.pem"], "not a CA"
    elif fault == "twice":
        paths, says = [first, first], "twice"
    elif fault == "five":
        for n in range(4):
            trustme.CA().cert_pem.write_to_path(tmp_path / f"{n}.pem")
        paths, says = [first, *(tmp_path / f"{n}.pem" for n in range(4))], "4 at most"
    done = make(tmp_path, *paths)
    assert done.returncode != 0 and says in done.stderr
    assert not (tmp_path / "cas.c").exists()


def test_the_builds_option_names_the_cas(tmp_path):
    """IOTC_FW_CAS, as a product sets it, gives its firmware the same list as the one tested above."""
    cas = ";".join(str(FW / f"cas/{name}.pem") for name in ("first", "second"))
    done = subprocess.run(["cmake", "-S", str(ROOT / "firmware"), "-B", str(tmp_path / "fw"), "-G", "Ninja",
                           f"-DCMAKE_TOOLCHAIN_FILE={ROOT / 'boards/mps2-an386/arm-none-eabi.cmake'}",
                           f"-DIOTC_FW_CAS={cas}"], capture_output=True, text=True, timeout=120, check=False)  # fmt: skip
    assert done.returncode == 0, done.stderr
    assert (tmp_path / "fw/cas/iotc_ref.c").read_bytes() == (FW / "cas/iotc_ref_two.c").read_bytes()
    assert "fw_cas_count = 0;" in (FW / "cas/iotc_ref.c").read_text()   # and without it, none
