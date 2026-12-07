"""PoC-1: TLS client authentication with an IDevID whose key stays in a
PKCS#11 token, through a PSA opaque driver in Mbed TLS 3.6 and 4.x.

requirements.md, section 6, "PoC-1", questions 1, 2 and 4. Question 3
(FreeRTOS with corePKCS11) is not covered here yet.
"""

from __future__ import annotations

import pytest
from cryptography.hazmat.primitives.asymmetric import ec

from tiny_test_harness import DutProcess

from conftest import Device, record_measurement

MBEDTLS = ["3.6", "4.1", "4"]
TLS = ["1.2", "1.3"]
VERSION_NAMES = {"1.2": "TLSv1.2", "1.3": "TLSv1.3"}


def provision(device: Device, pki, curve: str = "P-256", *, with_ca: bool = True, serial: str = "SN0001"):
    """The factory's part: a key generated in the token, its IDevID, and the
    issuing CA's certificate, all stored in the token."""
    public_key = device.generate_key(curve)
    device.write_cert(pki.idevid(public_key, serial), Device.LABEL, "01")
    if with_ca:
        device.write_cert(pki.idevid_ca.cert, f"{Device.LABEL}-ca", "02")


@pytest.mark.parametrize("tls", TLS)
@pytest.mark.parametrize("mbedtls", MBEDTLS)
def test_connects_with_the_key_in_the_token(journal, pki, device, broker, cloud_ca_file, mbedtls, tls):
    provision(device, pki)

    with DutProcess(journal, device.command(mbedtls, broker, cloud_ca_file, tls),
                    name="device", env=device.token.env) as dut:
        dut.start()
        opened = dut.wait_for_log("p11.opened")
        assert opened["bits"] == 256 and opened["chain"] is True
        handshake = dut.wait_for_log("tls.handshake")
        assert handshake["version"] == VERSION_NAMES[tls]
        # The handshake's only signature was made in the token.
        assert handshake["signatures"] == 1
        connack = dut.wait_for_log("mqtt.connack")
        assert connack["return_code"] == 0
        dut.wait_for_exit(code=0)

    # The broker authenticated the IDevID, and took its CN as the user name.
    connected = broker.wait_for_log("as poc-1")
    assert "u'device-SN0001'" in connected.attributes["line"]

    # The key was generated in the token and can never leave it (ID-3).
    device.token.expect_protected_key(Device.LABEL)

    record_measurement(test="connect", mbedtls=mbedtls, tls=tls, curve="P-256",
                       handshake_us=handshake["us"], sign_us=handshake["sign_us_max"],
                       ciphersuite=handshake["ciphersuite"])


@pytest.mark.parametrize("mbedtls", MBEDTLS)
def test_p384_key(journal, pki, device, broker, cloud_ca_file, mbedtls):
    """802.1AR also allows P-384 with SHA-384 (ID-5)."""
    provision(device, pki, "P-384")

    with DutProcess(journal, device.command(mbedtls, broker, cloud_ca_file, "1.3"),
                    name="device", env=device.token.env) as dut:
        dut.start()
        assert dut.wait_for_log("p11.opened")["bits"] == 384
        handshake = dut.wait_for_log("tls.handshake")
        assert dut.wait_for_log("mqtt.connack")["return_code"] == 0
        dut.wait_for_exit(code=0)
    record_measurement(test="connect", mbedtls=mbedtls, tls="1.3", curve="P-384",
                       handshake_us=handshake["us"], sign_us=handshake["sign_us_max"],
                       ciphersuite=handshake["ciphersuite"])


@pytest.mark.parametrize("tls", TLS)
@pytest.mark.parametrize("mbedtls", MBEDTLS)
def test_broker_rejects_a_certificate_for_another_key(journal, pki, device, broker, cloud_ca_file,
                                                      mbedtls, tls):
    """The token's key doesn't match the certificate, so the signature the
    token makes cannot verify. This shows the server really checks the
    signature made in the token, not just the certificate."""
    device.generate_key()
    other = ec.generate_private_key(ec.SECP256R1()).public_key()
    device.write_cert(pki.idevid(other, "SN0002"), Device.LABEL, "01")
    device.write_cert(pki.idevid_ca.cert, f"{Device.LABEL}-ca", "02")

    with DutProcess(journal, device.command(mbedtls, broker, cloud_ca_file, tls),
                    name="device", env=device.token.env) as dut:
        dut.start()
        dut.wait_for_log("p11.signed")
        # With TLS 1.2 the client sees the rejection in the handshake. With
        # TLS 1.3 it has finished its side by then, and sees it at the first
        # read. The broker's log says why, either way.
        broker.wait_for_log("bad signature")
        dut.wait_for_exit(code=1)
        assert dut.log_events("mqtt.connack") == []


@pytest.mark.parametrize("mbedtls", MBEDTLS)
def test_broker_rejects_a_device_without_its_ca_certificate(journal, pki, device, broker, cloud_ca_file,
                                                            mbedtls):
    """The broker trusts only the manufacturer's root, so the device must
    send the IDevID CA's certificate from the token too (ID-6)."""
    provision(device, pki, with_ca=False)

    with DutProcess(journal, device.command(mbedtls, broker, cloud_ca_file, "1.3"),
                    name="device", env=device.token.env) as dut:
        dut.start()
        assert dut.wait_for_log("p11.opened")["chain"] is False
        broker.wait_for_log("certificate verify failed")
        dut.wait_for_exit(code=1)
        assert dut.log_events("mqtt.connack") == []


@pytest.mark.parametrize("mbedtls", MBEDTLS)
def test_wrong_pin_stops_before_connecting(journal, pki, device, broker, cloud_ca_file, mbedtls, tmp_path):
    provision(device, pki)
    wrong = tmp_path / "wrong-pin"
    wrong.write_text("0000")

    with DutProcess(journal, device.command(mbedtls, broker, cloud_ca_file, "1.3", pin_file=wrong),
                    name="device", env=device.token.env) as dut:
        dut.start()
        error = dut.wait_for_log("p11.error")
        assert error["step"] == "C_Login"
        dut.wait_for_exit(code=1)
