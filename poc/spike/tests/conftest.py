"""Spike fixtures: an IDevID in a SoftHSM2 token, tiny-test-harness's MQTT
proxy ending the device's TLS, Mosquitto behind it, and a cloud-side client.

    spike-client --TLS, IDevID--> MqttProxy --TLS--> Mosquitto <--TLS-- cloud

The PKI imitates the manufacturer's and the cloud's (requirements, CLOUD-5):

    Test Manufacturer Root CA        trusted by the proxy, as a cloud service
      └─ Test Manufacturer IDevID CA   trusts a registered CA for JITR
           └─ IDevID                   key generated in the token, never leaves it

    Test Cloud CA                    trusted by the device
      └─ localhost                     the proxy's server certificate

The proxy checks the IDevID, then connects to the broker with a certificate
from the broker's own CA that has the IDevID's common name, so the broker
still sees the device's identity. The broker keeps sessions in memory only,
so restarting it loses them.

PoC-1's PKI code is copied here until tiny-test-harness's IDevID support
(harness TLS-9) is released.
"""

from __future__ import annotations

import datetime
import json
import os
import ssl
import subprocess
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Callable

import pytest
import trustme
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID, ObjectIdentifier

from tiny_test_harness import DutProcess
from tiny_test_harness.journal import ExpectationFailed
from tiny_test_harness.mqtt import Mosquitto, MqttClient
from tiny_test_harness.mqtt_proxy import MqttProxy
from tiny_test_harness.pkcs11 import SoftToken

from dns_server import DnsServer

ROOT = Path(__file__).resolve().parents[1]
# SPIKE_BUILD picks the build: linux (Mbed TLS's default configuration),
# linux-trim (config/trim) or linux-trim-restartable (config/trim-restartable).
BUILD = os.environ.get("SPIKE_BUILD", "linux")
BINARY = ROOT / "build" / BUILD / "spike-client"
# MBEDTLS_SSL_OUT_CONTENT_LEN of each build's configuration (config/).
SEND_BUFFER = 2048 if BUILD.startswith("linux-trim") else 16384
# Built with MBEDTLS_ECP_RESTARTABLE (test_restartable_ecc.py).
RESTARTABLE = BUILD.endswith("-restartable")
MEASUREMENTS = ROOT / "build" / "measurements.jsonl"
CLIENT_ID = "spike"
SERIAL = "SN0001"
DEVICE_CN = f"device-{SERIAL}"
KEY_LABEL = "idevid"

ID_ON_HARDWARE_MODULE_NAME = ObjectIdentifier("1.3.6.1.5.5.7.8.4")
TEST_HW_TYPE = ObjectIdentifier("2.999.1")
PADDING_EXTENSION = ObjectIdentifier("2.999.2")
NO_EXPIRY = datetime.datetime(9999, 12, 31, 23, 59, 59, tzinfo=datetime.timezone.utc)
CURVES = {"P-256": "EC:prime256v1", "P-384": "EC:secp384r1"}


def record_measurement(**values: object) -> None:
    MEASUREMENTS.parent.mkdir(exist_ok=True)
    with MEASUREMENTS.open("a") as out:
        out.write(json.dumps({"build": BUILD, **values}) + "\n")


# --- The manufacturer's and the cloud's PKI (PoC-1) --------------------------

def _pem(cert: x509.Certificate) -> bytes:
    return cert.public_bytes(serialization.Encoding.PEM)


def _name(cn: str, serial: str | None = None) -> x509.Name:
    attrs = [x509.NameAttribute(NameOID.ORGANIZATION_NAME, "lean-c-iot-client tests")]
    if serial is not None:
        attrs.append(x509.NameAttribute(NameOID.SERIAL_NUMBER, serial))
    attrs.append(x509.NameAttribute(NameOID.COMMON_NAME, cn))
    return x509.Name(attrs)


def _key_usage(*, ca: bool) -> x509.KeyUsage:
    return x509.KeyUsage(digital_signature=True, content_commitment=False, key_encipherment=False,
                         data_encipherment=False, key_agreement=False, key_cert_sign=ca, crl_sign=ca,
                         encipher_only=False, decipher_only=False)


@dataclass
class Ca:
    cert: x509.Certificate
    key: ec.EllipticCurvePrivateKey

    def issue(self, subject: x509.Name, public_key, *, ca: bool = False,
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
            .add_extension(x509.BasicConstraints(ca=ca, path_length=0 if ca else None), critical=True)
            .add_extension(_key_usage(ca=ca), critical=True)
            .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(self.key.public_key()),
                           critical=False)
            # RFC 5280 requires it in a CA certificate; Python 3.13's default
            # context (VERIFY_X509_STRICT) refuses a chain without it.
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(public_key), critical=False)
        )
        for extension in extensions:
            builder = builder.add_extension(extension, critical=False)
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
        .add_extension(_key_usage(ca=True), critical=True)
        .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
        .sign(key, hashes.SHA256())
    )
    return Ca(cert, key)


def _octets(n: int) -> bytes:
    """A DER OCTET STRING of n bytes in all."""
    body = n - 2
    for header in (2, 3, 4):
        body = n - header
        length = bytes([body]) if body < 0x80 else (
            b"\x81" + bytes([body]) if body < 0x100 else b"\x82" + body.to_bytes(2, "big"))
        if 1 + len(length) == header:
            return b"\x04" + length + b"\x00" * body
    raise ValueError(n)


def certificate_message(cert: bytes, chain: bytes, tls13: bool) -> int:
    """The client's Certificate handshake message, in bytes (src/identity.c)."""
    per_cert = 5 if tls13 else 3
    return 4 + (1 if tls13 else 0) + 3 + 2 * per_cert + len(cert) + len(chain)


def _hardware_module_name(serial: bytes) -> bytes:
    """DER of HardwareModuleName ::= SEQUENCE { hwType OID 2.999.1, hwSerialNum OCTET STRING }."""
    oid = b"\x06\x03\x88\x37\x01"
    body = oid + b"\x04" + bytes([len(serial)]) + serial
    return b"\x30" + bytes([len(body)]) + body


@dataclass
class Pki:
    manufacturer_root: Ca
    idevid_ca: Ca
    cloud_root: Ca

    def idevid(self, public_key, serial: str, padding: int = 0) -> x509.Certificate:
        """An IEEE 802.1AR IDevID: serialNumber in the subject, the
        HardwareModuleName in subjectAltName, and no expiry (ID-7).
        padding: bytes of an extra, unknown, non-critical extension, to make
        the certificate as large as a test needs."""
        extensions: list = [x509.SubjectAlternativeName(
            [x509.OtherName(ID_ON_HARDWARE_MODULE_NAME, _hardware_module_name(serial.encode()))])]
        if padding > 0:
            extensions.append(x509.UnrecognizedExtension(PADDING_EXTENSION, _octets(padding)))
        return self.idevid_ca.issue(_name(f"device-{serial}", serial), public_key,
                                    not_after=NO_EXPIRY, extensions=extensions)


@pytest.fixture(scope="session")
def pki() -> Pki:
    root = make_root("Test Manufacturer Root CA")
    key = ec.generate_private_key(ec.SECP256R1())
    idevid_ca = Ca(root.issue(_name("Test Manufacturer IDevID CA"), key.public_key(), ca=True), key)
    return Pki(root, idevid_ca, make_root("Test Cloud CA"))


# --- The token, as a factory leaves it ---------------------------------------

class Token:
    """A SoftHSM2 token with an IDevID: the key generated in the token, the
    certificate and its issuing CA's written next to it."""

    def __init__(self, token: SoftToken, workdir: Path):
        self.token = token
        self.workdir = workdir

    def tool(self, *args: str) -> None:
        command = ["pkcs11-tool", "--module", self.token.module, "--token-label", self.token.label,
                   "--login", "--pin", self.token.pin, *args]
        result = subprocess.run(command, env={**self.token.env, "PATH": "/usr/bin:/usr/local/bin"},
                                capture_output=True, text=True, timeout=30)
        if result.returncode != 0:
            raise RuntimeError(f"pkcs11-tool {' '.join(args)}: {result.stderr.strip()}")

    def provision(self, pki: Pki, curve: str = "P-256", serial: str = SERIAL,
                  certificate_message: tuple[int, bool] | None = None) -> None:
        """certificate_message=(n, tls13): pad the IDevID so that the
        client's Certificate message is exactly n bytes."""
        self.tool("--keypairgen", "--key-type", CURVES[curve], "--usage-sign", "--sensitive",
                  "--label", KEY_LABEL, "--id", "01")
        out = self.workdir / "pub.der"
        self.tool("--read-object", "--type", "pubkey", "--label", KEY_LABEL, "--output-file", str(out))
        public_key = serialization.load_der_public_key(out.read_bytes())
        cert = pki.idevid(public_key, serial)
        if certificate_message is not None:
            cert = self._padded(pki, public_key, serial, *certificate_message)
        self._write(cert, KEY_LABEL, "01")
        self._write(pki.idevid_ca.cert, f"{KEY_LABEL}-ca", "02")

    @staticmethod
    def _padded(pki: Pki, public_key, serial: str, target: int, tls13: bool) -> x509.Certificate:
        """Adjust the padding until the message is exactly target bytes.
        ECDSA signatures vary by a few bytes, so it may take a few tries."""
        der = serialization.Encoding.DER
        chain = pki.idevid_ca.cert.public_bytes(der)
        padding = 0
        for _ in range(50):
            cert = pki.idevid(public_key, serial, padding)
            size = certificate_message(cert.public_bytes(der), chain, tls13)
            if size == target:
                return cert
            padding = max(padding + target - size, 3)
        raise RuntimeError(f"could not make a Certificate message of {target} bytes")

    def _write(self, cert: x509.Certificate, label: str, object_id: str) -> None:
        path = self.workdir / f"{label}.der"
        path.write_bytes(cert.public_bytes(serialization.Encoding.DER))
        self.tool("--write-object", str(path), "--type", "cert", "--label", label, "--id", object_id)


@pytest.fixture
def token(request, journal, tmp_path, pki) -> Token:
    """A token with a P-256 IDevID. Indirectly parametrized with
    {"certificate_message": (n, tls13)}: the IDevID padded to that size."""
    t = Token(SoftToken(journal, tmp_path / "token"), tmp_path)
    t.provision(pki, **getattr(request, "param", {}))
    return t


# --- The cloud side ------------------------------------------------------------

@pytest.fixture(scope="session")
def broker_ca() -> trustme.CA:
    return trustme.CA()


def client_context(ca: trustme.CA, common_name: str) -> ssl.SSLContext:
    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
    ca.configure_trust(context)
    ca.issue_cert(f"{common_name}.test", common_name=common_name).configure_cert(context)
    return context


@pytest.fixture
def broker(journal, tmp_path, broker_ca):
    files = tmp_path / "broker"
    files.mkdir()
    server = broker_ca.issue_cert("localhost")
    server.cert_chain_pems[0].write_to_path(files / "cert.pem")
    server.private_key_pem.write_to_path(files / "key.pem")
    broker_ca.cert_pem.write_to_path(files / "ca.pem")
    with Mosquitto(journal, files, certfile=files / "cert.pem", keyfile=files / "key.pem",
                   cafile=files / "ca.pem", persistence=False) as broker:
        broker.start()
        yield broker


def proxy_server_context(pki: Pki, workdir: Path, trusted: x509.Certificate) -> ssl.SSLContext:
    """The proxy's TLS server, as the cloud service: a certificate from the
    cloud CA, and client certificates checked against `trusted` only (the
    manufacturer's root), so the device must send its IDevID CA too (ID-6)."""
    key = ec.generate_private_key(ec.SECP256R1())
    cert = pki.cloud_root.issue(_name("localhost"), key.public_key(),
                                extensions=[x509.SubjectAlternativeName([x509.DNSName("localhost")])])
    (workdir / "proxy.pem").write_bytes(_pem(cert))
    (workdir / "proxy.key").write_bytes(key.private_bytes(
        serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
    context = ssl.create_default_context(ssl.Purpose.CLIENT_AUTH)
    context.load_cert_chain(workdir / "proxy.pem", workdir / "proxy.key")
    context.load_verify_locations(cadata=_pem(trusted).decode())
    context.verify_mode = ssl.CERT_REQUIRED
    return context


@pytest.fixture
def proxy(request, journal, broker, broker_ca, pki, tmp_path):
    """The cloud service. @pytest.mark.cloud_trusts_another_root: it trusts
    a root that didn't issue the device's IDevID CA."""
    trusted = pki.manufacturer_root.cert
    if request.node.get_closest_marker("cloud_trusts_another_root"):
        trusted = make_root("Another Manufacturer Root CA").cert

    def upstream(certificate: dict | None) -> ssl.SSLContext:
        return client_context(broker_ca, (certificate or {}).get("common_name") or "unknown")

    with MqttProxy(journal, "localhost", broker.port, name="mqtt",
                   server_context=proxy_server_context(pki, tmp_path, trusted),
                   upstream_context=upstream) as proxy:
        yield proxy


@pytest.fixture
def cloud(journal, broker, broker_ca):
    with MqttClient(journal, "localhost", broker.port, subscribe=["poc/out"],
                    ssl_context=client_context(broker_ca, "cloud")) as cloud:
        yield cloud


@pytest.fixture
def cloud_ca_file(pki, tmp_path) -> Path:
    path = tmp_path / "cloud-ca.pem"
    path.write_bytes(_pem(pki.cloud_root.cert))
    return path


BROKER_NAME = "broker.test"


@pytest.fixture
def dns(journal):
    """The device's DNS server: BROKER_NAME is the proxy's address."""
    with DnsServer(journal, {BROKER_NAME: "127.0.0.1"}) as server:
        yield server


# --- The device ----------------------------------------------------------------

@pytest.fixture
def device(journal, proxy, token, cloud_ca_file):
    """Start spike-client against the proxy: device(publish_every=500, tls="1.2", ...)."""
    if not BINARY.exists():
        pytest.fail(f"{BINARY} is missing: run scripts/build.sh first")
    duts: list[DutProcess] = []

    def start(**options: Any) -> DutProcess:
        command = [str(BINARY), "--port", str(proxy.port), "--client-id", CLIENT_ID,
                   "--ca", str(cloud_ca_file), "--module", token.token.module,
                   "--token", token.token.label, "--key", KEY_LABEL,
                   "--pin-file", str(token.token.pin_file)]
        for name, value in options.items():
            flag = "--" + name.replace("_", "-")
            command += [flag] if value is True else [flag, str(value)]
        dut = DutProcess(journal, command, name="device", env=token.token.env)
        duts.append(dut)
        dut.start()
        return dut

    yield start
    for dut in duts:
        dut.close()


def event(dut: DutProcess, name: str, timeout: float = 5.0, after: int = 0,
          where: Callable[[dict], bool] | None = None, **fields: Any):
    """The first log event `name` after journal record `after` whose fields
    match, waiting for it. Unlike wait_for_log(), it does not skip other
    events, so tests can look for events in any order."""
    deadline = time.monotonic() + timeout
    while True:
        for e in dut.log_events(name):
            if e.record.seq > after and all(e.get(k) == v for k, v in fields.items()) \
                    and (where is None or where(e.fields)):
                return e
        if time.monotonic() > deadline:
            raise ExpectationFailed(f"device: no {name} {fields} within {timeout:g} s")
        time.sleep(0.02)
