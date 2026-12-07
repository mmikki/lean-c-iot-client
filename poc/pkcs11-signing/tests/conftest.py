"""PoC-1 fixtures: a test manufacturer PKI, IDevIDs in SoftHSM2 tokens, and
a Mosquitto broker that requires client certificates.

The PKI imitates the setup in requirements Q-1 and CLOUD-5:

    Test Manufacturer Root CA        trusted by the broker (as AWS trusts a
      └─ Test Manufacturer IDevID CA   registered CA for JITR)
           └─ IDevID                   key generated in the token, never leaves it

    Test Cloud CA                    trusted by the device
      └─ localhost                     the broker's server certificate
"""

from __future__ import annotations

import datetime
import json
import subprocess
from dataclasses import dataclass
from pathlib import Path

import pytest
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID, ObjectIdentifier

from tiny_test_harness.mqtt import Mosquitto
from tiny_test_harness.pkcs11 import SoftToken

ROOT = Path(__file__).resolve().parents[1]
MEASUREMENTS = ROOT / "build" / "measurements.jsonl"

# IEEE 802.1AR / RFC 4108: HardwareModuleName in subjectAltName's otherName.
ID_ON_HARDWARE_MODULE_NAME = ObjectIdentifier("1.3.6.1.5.5.7.8.4")
# A made-up hardware type OID for the test device.
TEST_HW_TYPE = ObjectIdentifier("1.3.6.1.4.1.55555.1.1")
# 802.1AR: an IDevID that never expires has notAfter 99991231235959Z.
NO_EXPIRY = datetime.datetime(9999, 12, 31, 23, 59, 59, tzinfo=datetime.timezone.utc)

CURVES = {"P-256": (ec.SECP256R1(), "EC:prime256v1"), "P-384": (ec.SECP384R1(), "EC:secp384r1")}


def client_binary(mbedtls: str) -> Path:
    path = ROOT / "build" / mbedtls / "poc-client"
    if not path.exists():
        pytest.fail(f"{path} is missing: run scripts/build.sh first")
    return path


def record_measurement(**values: object) -> None:
    MEASUREMENTS.parent.mkdir(exist_ok=True)
    with MEASUREMENTS.open("a") as out:
        out.write(json.dumps(values) + "\n")


def _der(cert: x509.Certificate) -> bytes:
    return cert.public_bytes(serialization.Encoding.DER)


def _pem(cert: x509.Certificate) -> bytes:
    return cert.public_bytes(serialization.Encoding.PEM)


def _name(cn: str, **extra: str) -> x509.Name:
    attrs = [x509.NameAttribute(NameOID.ORGANIZATION_NAME, "lean-c-iot-client tests")]
    if "serial" in extra:
        attrs.append(x509.NameAttribute(NameOID.SERIAL_NUMBER, extra["serial"]))
    attrs.append(x509.NameAttribute(NameOID.COMMON_NAME, cn))
    return x509.Name(attrs)


@dataclass
class Ca:
    cert: x509.Certificate
    key: ec.EllipticCurvePrivateKey

    def issue(self, subject: x509.Name, public_key, *, ca: bool = False, path_length: int | None = None,
              not_after: datetime.datetime | None = None, extensions=()) -> x509.Certificate:
        now = datetime.datetime.now(datetime.timezone.utc)
        builder = (
            x509.CertificateBuilder()
            .subject_name(subject)
            .issuer_name(self.cert.subject)
            .public_key(public_key)
            .serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(minutes=5))
            .not_valid_after(not_after or now + datetime.timedelta(days=30))
            .add_extension(x509.BasicConstraints(ca=ca, path_length=path_length), critical=True)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(public_key), critical=False)
            .add_extension(
                x509.AuthorityKeyIdentifier.from_issuer_public_key(self.key.public_key()), critical=False
            )
        )
        if ca:
            builder = builder.add_extension(
                x509.KeyUsage(digital_signature=True, content_commitment=False, key_encipherment=False,
                              data_encipherment=False, key_agreement=False, key_cert_sign=True,
                              crl_sign=True, encipher_only=False, decipher_only=False),
                critical=True,
            )
        for extension, critical in extensions:
            builder = builder.add_extension(extension, critical=critical)
        return builder.sign(self.key, hashes.SHA256())


def make_root(cn: str) -> Ca:
    key = ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (
        x509.CertificateBuilder()
        .subject_name(_name(cn))
        .issuer_name(_name(cn))
        .public_key(key.public_key())
        .serial_number(x509.random_serial_number())
        .not_valid_before(now - datetime.timedelta(minutes=5))
        .not_valid_after(now + datetime.timedelta(days=365))
        .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
        .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
        .add_extension(
            x509.KeyUsage(digital_signature=True, content_commitment=False, key_encipherment=False,
                          data_encipherment=False, key_agreement=False, key_cert_sign=True,
                          crl_sign=True, encipher_only=False, decipher_only=False),
            critical=True,
        )
        .sign(key, hashes.SHA256())
    )
    return Ca(cert, key)


@dataclass
class Pki:
    manufacturer_root: Ca
    idevid_ca: Ca
    cloud_root: Ca

    def idevid(self, public_key, serial: str) -> x509.Certificate:
        """An IEEE 802.1AR IDevID: serialNumber in the subject, the
        HardwareModuleName in subjectAltName, and no expiry."""
        hw_name = _hardware_module_name(TEST_HW_TYPE, serial.encode())
        return self.idevid_ca.issue(
            _name(f"device-{serial}", serial=serial),
            public_key,
            not_after=NO_EXPIRY,
            extensions=[
                (x509.SubjectAlternativeName([x509.OtherName(ID_ON_HARDWARE_MODULE_NAME, hw_name)]), False),
                (x509.KeyUsage(digital_signature=True, content_commitment=False, key_encipherment=False,
                               data_encipherment=False, key_agreement=False, key_cert_sign=False,
                               crl_sign=False, encipher_only=False, decipher_only=False), True),
            ],
        )


def _hardware_module_name(hw_type: ObjectIdentifier, serial: bytes) -> bytes:
    """DER of HardwareModuleName ::= SEQUENCE { hwType OID, hwSerialNum OCTET STRING }."""
    oid = _oid_der(hw_type.dotted_string)
    octets = b"\x04" + bytes([len(serial)]) + serial
    body = oid + octets
    return b"\x30" + bytes([len(body)]) + body


def _oid_der(dotted: str) -> bytes:
    parts = [int(p) for p in dotted.split(".")]
    out = bytearray([40 * parts[0] + parts[1]])
    for part in parts[2:]:
        chunk = [part & 0x7F]
        part >>= 7
        while part:
            chunk.append(0x80 | (part & 0x7F))
            part >>= 7
        out.extend(reversed(chunk))
    return b"\x06" + bytes([len(out)]) + bytes(out)


@pytest.fixture(scope="session")
def pki() -> Pki:
    manufacturer_root = make_root("Test Manufacturer Root CA")
    idevid_ca_key = ec.generate_private_key(ec.SECP256R1())
    idevid_ca = Ca(
        manufacturer_root.issue(_name("Test Manufacturer IDevID CA"), idevid_ca_key.public_key(),
                                ca=True, path_length=0),
        idevid_ca_key,
    )
    return Pki(manufacturer_root, idevid_ca, make_root("Test Cloud CA"))


class Device:
    """A token with an IDevID in it, as a factory would leave it: the key was
    generated in the token, and the certificates were written next to it."""

    LABEL = "idevid"

    def __init__(self, token: SoftToken, workdir: Path):
        self.token = token
        self.workdir = workdir

    def tool(self, *args: str) -> subprocess.CompletedProcess:
        command = ["pkcs11-tool", "--module", self.token.module, "--token-label", self.token.label,
                   "--login", "--pin", self.token.pin, *args]
        result = subprocess.run(command, env={**self.token.env, "PATH": "/usr/bin:/usr/local/bin"},
                                capture_output=True, text=True, timeout=30)
        if result.returncode != 0:
            raise RuntimeError(f"pkcs11-tool {' '.join(args)}: {result.stderr.strip()}")
        return result

    def generate_key(self, curve: str = "P-256"):
        self.tool("--keypairgen", "--key-type", CURVES[curve][1], "--usage-sign", "--sensitive",
                  "--label", self.LABEL, "--id", "01")
        out = self.workdir / "pub.der"
        self.tool("--read-object", "--type", "pubkey", "--label", self.LABEL, "--output-file", str(out))
        return serialization.load_der_public_key(out.read_bytes())

    def write_cert(self, cert: x509.Certificate, label: str, object_id: str) -> None:
        path = self.workdir / f"{label}.der"
        path.write_bytes(_der(cert))
        self.tool("--write-object", str(path), "--type", "cert", "--label", label, "--id", object_id)

    def command(self, mbedtls: str, broker: Mosquitto, ca_file: Path, tls: str, *,
                pin_file: Path | None = None, client_id: str = "poc-1") -> list[str]:
        return [
            str(client_binary(mbedtls)),
            "--host", "127.0.0.1", "--port", str(broker.port), "--ca", str(ca_file),
            "--module", self.token.module, "--token", self.token.label, "--key", self.LABEL,
            "--pin-file", str(pin_file or self.token.pin_file), "--tls", tls, "--client-id", client_id,
        ]


@pytest.fixture
def device(journal, tmp_path) -> Device:
    token = SoftToken(journal, tmp_path / "token")
    return Device(token, tmp_path)


@pytest.fixture
def cloud_ca_file(pki, tmp_path) -> Path:
    path = tmp_path / "cloud-ca.pem"
    path.write_bytes(_pem(pki.cloud_root.cert))
    return path


@pytest.fixture
def broker(journal, pki, tmp_path):
    """Mosquitto with TLS. It trusts only the manufacturer's root, so a
    device must send its IDevID CA certificate too (ID-6)."""
    files = tmp_path / "broker"
    files.mkdir()
    key = ec.generate_private_key(ec.SECP256R1())
    server = pki.cloud_root.issue(
        _name("localhost"), key.public_key(),
        extensions=[(x509.SubjectAlternativeName([x509.DNSName("localhost")]), False)],
    )
    (files / "cert.pem").write_bytes(_pem(server))
    (files / "key.pem").write_bytes(
        key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                          serialization.NoEncryption())
    )
    (files / "ca.pem").write_bytes(_pem(pki.manufacturer_root.cert))
    with Mosquitto(journal, files, certfile=files / "cert.pem", keyfile=files / "key.pem",
                   cafile=files / "ca.pem", persistence=False) as broker:
        broker.start()
        yield broker
