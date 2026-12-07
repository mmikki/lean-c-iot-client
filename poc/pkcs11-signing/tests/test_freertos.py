"""PoC-1, part 3: the client as FreeRTOS firmware, in QEMU's mps2-an385
(Cortex-M3).

There are two firmwares (freertos/, built by scripts/build-freertos.sh),
each with a software PKCS#11 token linked in, because the board has no
secure element:
- fw-4: Mbed TLS 4 with the stub token on PSA (src/psa_token.c);
- fw-3.6: Mbed TLS 3.6 with corePKCS11, as FreeRTOS's own integrations do.
Either way the token signs with the same Mbed TLS as the client (R-9).

The token's objects, the broker's address and the trust
anchors come from a configuration blob that QEMU loads into RAM
(freertos/fw_main.c describes the format). QEMU's user network takes the
firmware's connection to 10.0.2.2 to the host's 127.0.0.1, where the
broker listens.

The firmware writes its JSON log events to UART0, which QEMU sends to its
stderr, and stops QEMU through semihosting with the client's exit code.
"""

from __future__ import annotations

import os
import struct
from pathlib import Path

import pytest
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec

from tiny_test_harness import DutProcess

from conftest import ROOT, record_measurement

BUILDS = ["4", "4.1", "3.6"]
BLOB_ADDR = 0x20380000   # freertos/board/mps2_m3.ld
TIMEOUT = float(os.environ.get("POC_QEMU_TIMEOUT", "60"))   # per wait

TAG = {
    "key": 1, "cert": 2, "chain": 3, "cloud_ca": 4, "broker_ip": 5, "port": 6,
    "tls": 7, "client_id": 8, "server_name": 9, "seed": 10, "mode": 11,
}


def blob(**values: bytes) -> bytes:
    out = bytearray(b"PCFG")
    for name, value in values.items():
        out += struct.pack("<HH", TAG[name], len(value)) + value
    out += struct.pack("<HH", 0, 0)
    return bytes(out)


def qemu(firmware: Path, blob_file: Path) -> list[str]:
    return [
        "qemu-system-arm", "-machine", "mps2-an385", "-cpu", "cortex-m3",
        "-kernel", str(firmware), "-monitor", "null", "-nographic",
        "-semihosting-config", "enable=on,target=native",
        "-chardev", "file,id=uart,path=/dev/stderr", "-serial", "chardev:uart",
        "-netdev", "user,id=n0", "-net", "nic,model=lan9118,netdev=n0",
        "-device", f"loader,file={blob_file},addr={BLOB_ADDR:#x},force-raw=on",
    ]


def firmware(build: str) -> Path:
    path = ROOT / "build" / f"fw-{build}" / "poc-fw.axf"
    if not path.exists():
        pytest.fail(f"{path} is missing: run scripts/build-freertos.sh first")
    return path


def private_key_value(build: str, key: ec.EllipticCurvePrivateKey) -> bytes:
    """The stub token takes the scalar; corePKCS11 parses DER."""
    if build.startswith("4"):
        return key.private_numbers().private_value.to_bytes(32, "big")
    return key.private_bytes(serialization.Encoding.DER,
                             serialization.PrivateFormat.TraditionalOpenSSL,
                             serialization.NoEncryption())


def device_blob(pki, tmp_path: Path, broker, *, build: str, tls: str, mode: str, serial: str,
                cloud_ca: bytes | None = None) -> Path:
    key = ec.generate_private_key(ec.SECP256R1())
    der = serialization.Encoding.DER
    path = tmp_path / "config.bin"
    path.write_bytes(blob(
        key=private_key_value(build, key),
        cert=pki.idevid(key.public_key(), serial).public_bytes(der),
        chain=pki.idevid_ca.cert.public_bytes(der),
        cloud_ca=cloud_ca or pki.cloud_root.cert.public_bytes(serialization.Encoding.PEM),
        broker_ip=bytes([10, 0, 2, 2]),
        port=struct.pack("<H", broker.port),
        tls=tls.encode(),
        client_id=b"poc-fw",
        server_name=b"localhost",
        seed=os.urandom(32),   # TEST ONLY: stands in for the board's TRNG
        # The stub token's mode; corePKCS11 has none.
        **({"mode": mode.encode()} if build.startswith("4") else {}),
    ))
    return path


@pytest.mark.parametrize("tls", ["1.2", "1.3"])
@pytest.mark.parametrize("build,mode", [("4", "eager"), ("4", "lazy"), ("4.1", "eager"), ("4.1", "lazy"),
                                        ("4.1-trim", "eager"), ("3.6", "corepkcs11")])
def test_firmware_connects_with_its_idevid(journal, pki, broker, tmp_path, build, mode, tls):
    config = device_blob(pki, tmp_path, broker, build=build, tls=tls, mode=mode, serial="SN0200")
    with DutProcess(journal, qemu(firmware(build), config), name="device") as dut:
        dut.start()
        dut.wait_for_log("tcp.connected", timeout=TIMEOUT)
        opened = dut.wait_for_log("p11.opened", timeout=TIMEOUT)
        if build.startswith("4"):
            assert opened["public_key"] == "token"
            signed = dut.wait_for_log("psa_token.signed", timeout=TIMEOUT)
            assert signed["inside_driver"] is True
            assert signed["status"] == 0
        else:
            # corePKCS11 has no public key object here: the client takes the
            # key from the certificate.
            assert opened["public_key"] == "certificate"
            dut.wait_for_log("p11.signed", timeout=TIMEOUT)
        handshake = dut.wait_for_log("tls.handshake", timeout=TIMEOUT)
        assert handshake["version"] == f"TLSv{tls}"
        assert dut.wait_for_log("mqtt.connack", timeout=TIMEOUT)["return_code"] == 0
        resources = dut.wait_for_log("fw.resources", timeout=TIMEOUT)
        dut.wait_for_exit(timeout=TIMEOUT, code=0)
    connected = broker.wait_for_log("as poc-fw")
    assert "u'device-SN0200'" in connected.attributes["line"]
    # Mbed TLS's memory is all returned after the connection is closed.
    assert resources["mbedtls_heap_leaked"] == 0
    # corePKCS11's C_Initialize re-initialises PSA's three global mutexes,
    # which Mbed TLS had already created: the old ones are lost (README, R-9).
    assert resources["mutexes_leaked"] == (0 if build.startswith("4") else 3)
    record_measurement(test="freertos", build=f"fw-{build}", mode=mode, tls=tls,
                       handshake_us=handshake["us"], sign_us=handshake["sign_us_max"],
                       stack_used_bytes=resources["stack_used_bytes"],
                       mbedtls_heap_peak=resources["mbedtls_heap_peak"],
                       mbedtls_allocs=resources["mbedtls_allocs"],
                       mutexes_leaked=resources["mutexes_leaked"])


@pytest.mark.parametrize("build", BUILDS)
def test_firmware_rejects_an_untrusted_broker(journal, pki, broker, tmp_path, build):
    """The firmware checks the broker's certificate (TLS-4) when it trusts
    some other root than the broker's."""
    other = pki.manufacturer_root.cert.public_bytes(serialization.Encoding.PEM)
    config = device_blob(pki, tmp_path, broker, build=build, tls="1.3", mode="eager",
                         serial="SN0201", cloud_ca=other)
    with DutProcess(journal, qemu(firmware(build), config), name="device") as dut:
        dut.start()
        failed = dut.wait_for_log("tls.handshake_failed", timeout=TIMEOUT)
        assert failed["verify"] != 0
        dut.wait_for_exit(timeout=TIMEOUT, code=1)
