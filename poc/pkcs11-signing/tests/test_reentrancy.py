"""PoC-1, R-9: can the PKCS#11 token re-enter Mbed TLS's PSA core from
inside our opaque driver?

On FreeRTOS, a software token on the same Mbed TLS (corePKCS11, or a stub
on PSA) signs by calling Mbed TLS while the PSA core is already inside its
own psa_sign_hash() for the IDevID. poc-client-reentrant has such a token
linked in (src/psa_token.c), so the whole chain runs in one Mbed TLS:

    psa_sign_hash(IDevID) -> our driver -> C_Sign -> psa_sign_hash(volatile key)

Each build runs without and with Mbed TLS's mutexes (MBEDTLS_THREADING_C),
since an RTOS build has them.
"""

from __future__ import annotations

from pathlib import Path

import pytest
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

from tiny_test_harness import DutProcess

from conftest import ROOT, Device, record_measurement

BUILDS = ["3.6", "3.6-mt", "4.1", "4.1-mt", "4", "4-mt"]
MODES = ["eager", "lazy"]
TLS = ["1.2", "1.3"]


def binary(build: str) -> Path:
    path = ROOT / "build" / build / "poc-client-reentrant"
    if not path.exists():
        pytest.fail(f"{path} is missing: run scripts/build.sh first")
    return path


@pytest.fixture
def stub_token(pki, tmp_path) -> Path:
    """The stub token's files: a P-256 key, its IDevID and the IDevID CA."""
    directory = tmp_path / "psa-token"
    directory.mkdir()
    key = ec.generate_private_key(ec.SECP256R1())
    (directory / "key.raw").write_bytes(key.private_numbers().private_value.to_bytes(32, "big"))
    der = serialization.Encoding.DER
    (directory / "idevid.der").write_bytes(pki.idevid(key.public_key(), "SN0100").public_bytes(der))
    (directory / "idevid-ca.der").write_bytes(pki.idevid_ca.cert.public_bytes(der))
    return directory


def command(build: str, broker, ca_file: Path, tls: str) -> list[str]:
    return [
        str(binary(build)), "--host", "127.0.0.1", "--port", str(broker.port), "--ca", str(ca_file),
        "--module", "builtin", "--token", "psa-token", "--key", Device.LABEL,
        "--tls", tls, "--client-id", "poc-r9",
    ]


@pytest.mark.parametrize("tls", TLS)
@pytest.mark.parametrize("mode", MODES)
@pytest.mark.parametrize("build", BUILDS)
def test_token_signs_through_the_same_psa_core(journal, broker, cloud_ca_file, stub_token, build, mode, tls):
    env = {"PSA_TOKEN_DIR": str(stub_token), "PSA_TOKEN_MODE": mode}
    with DutProcess(journal, command(build, broker, cloud_ca_file, tls), name="device", env=env) as dut:
        dut.start()
        signed = dut.wait_for_log("psa_token.signed")
        # The inner psa_sign_hash() ran inside the outer one, and succeeded.
        assert signed["inside_driver"] is True
        assert signed["mode"] == mode
        assert signed["status"] == 0
        handshake = dut.wait_for_log("tls.handshake")
        assert dut.wait_for_log("mqtt.connack")["return_code"] == 0
        dut.wait_for_exit(code=0)
    connected = broker.wait_for_log("as poc-r9")
    assert "u'device-SN0100'" in connected.attributes["line"]
    record_measurement(test="reentrant", build=build, mode=mode, tls=tls,
                       handshake_us=handshake["us"], sign_us=handshake["sign_us_max"])


@pytest.mark.parametrize("build", ["3.6", "4.1", "4"])
def test_psa_call_under_the_slot_mutex_is_harmless_without_threading(journal, broker, cloud_ca_file,
                                                                      stub_token, build):
    """The hazard hook calls the PSA API from get_builtin_key. Without
    MBEDTLS_THREADING_C there is no mutex, and it happens to work."""
    env = {"PSA_TOKEN_DIR": str(stub_token), "POC_HAZARD_PSA_IN_GET_BUILTIN_KEY": "1"}
    with DutProcess(journal, command(build, broker, cloud_ca_file, "1.3"), name="device", env=env) as dut:
        dut.start()
        assert dut.wait_for_log("mqtt.connack")["return_code"] == 0
        dut.wait_for_exit(code=0)


@pytest.mark.parametrize("build", ["3.6-mt", "4-mt"])
def test_psa_call_under_the_slot_mutex_deadlocks_with_threading(journal, broker, cloud_ca_file,
                                                                stub_token, build):
    """With MBEDTLS_THREADING_C, the PSA core holds its key slot mutex while
    it asks the driver for a built-in key. A PSA call from there waits for
    that mutex forever. So the driver's get_builtin_key, and anything it
    calls, must never call the PSA API."""
    env = {"PSA_TOKEN_DIR": str(stub_token), "POC_HAZARD_PSA_IN_GET_BUILTIN_KEY": "1"}
    with DutProcess(journal, command(build, broker, cloud_ca_file, "1.3"), name="device", env=env) as dut:
        dut.start()
        dut.wait_for_log("p11.opened")
        dut.expect_no_log("tls.handshake", duration=3.0)
        assert dut.running
        dut.kill()
