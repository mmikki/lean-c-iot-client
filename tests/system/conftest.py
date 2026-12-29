"""Fixtures for the system tests (docs/api-design.md, section 14, 5c): the
reference application, iotc-ref, as the device under test, with its IDevID
in a SoftHSM2 token, or a TPM's, as a factory leaves it, against Mosquitto
or EMQX, through tiny-test-harness.

    device -> link (TcpProxy) -> [mqtt_proxy (MqttProxy)] -> broker (Mosquitto or EMQX)
                                                               ^
                                                    cloud (MqttClient)

- The manufacturer's PKI (`tiny_test_harness.pki`) issues the IDevID. The
  broker, and the MQTT proxy when a test uses it, trust only its root.
- The server CA (trustme) issues the broker's and the proxy's certificates,
  for localhost and broker.test. The device trusts only its root, as DER.
- `link` leads to the MQTT proxy when the test asks for `mqtt_proxy`, which
  ends TLS and sees each packet; otherwise straight to the broker, which
  then checks the device's chain itself.
- The broker has the access rules of the AsyncAPI document's `test-broker`
  (client-plan.md, section 8): a device writes only `d2c/{serial}/#` and
  reads only `c2d/{serial}/#`, its user name being its certificate's
  common name. The cloud may use every topic.
- `handler` plays the cloud's side of registration and configuration
  (api/asyncapi.yaml), and checks every message, both ways, against the
  contract's schemas.
- `other_device` is a second device, SN-0002, with its own IDevID, for
  what one device may try against another.

IOTC_REF names the binary (build/gcc/iotc-ref by default), the reconciled
model's; the tests in simple/ run iotc-ref-simple beside it, the simple
configuration model's (api-design.md, section 25).
IOTC_MQTT_V311=1 says it is the MQTT 3.1.1 build, and IOTC_TOKEN=tpm puts
the IDevID in a tpm2-pkcs11 token on a software TPM instead of SoftHSM2.
IOTC_BROKER=emqx runs the broker as EMQX (emqx.py) instead of Mosquitto,
with the same rules, and only the tests marked `emqx` (api-design.md,
section 27.2); the others are skipped.

Limits of this setup:
- A test of the device's own PINGRESP timeout needs a keep-alive of 5 s or
  more. Mosquitto closes a client that has been silent for 1.5 times the
  keep-alive, and coreMQTT waits MQTT_PINGRESP_TIMEOUT_MS, 5 s, after its
  PINGREQ. With less, the broker ends the connection first, and the device
  sees it as lost, not as a ping timeout.
- A lost PUBACK is tested with a dropped connection after it, as
  IOTC_ACK_TIMEOUT_MS, 30 s, is too long for a test.
"""

from __future__ import annotations

import os
import ssl
import sys
from pathlib import Path
from collections.abc import Iterator
from types import SimpleNamespace

import datetime
import pytest
import trustme
from jsonschema import Draft7Validator
from cryptography import x509
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.serialization import Encoding, NoEncryption, PrivateFormat, load_pem_private_key
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID

from tiny_test_harness import DutProcess, Record, TcpProxy
from tiny_test_harness.mqtt import Mosquitto, MqttClient
from tiny_test_harness.mqtt_proxy import MqttProxy
from tiny_test_harness.pkcs11 import SoftToken
from tiny_test_harness.pki import CertificateAuthority
from tiny_test_harness.tpm import TpmToken

from dns_server import DnsServer  # pytest puts this directory on sys.path
from emqx import Emqx

ROOT = Path(__file__).parents[2]
sys.path.insert(0, str(ROOT / "api"))
from check_api import payload_validator  # noqa: E402  the contract's own schemas
IOTC_REF = Path(os.environ.get("IOTC_REF", ROOT / "build/gcc/iotc-ref"))
IOTC_REF_SIMPLE = IOTC_REF.with_name("iotc-ref-simple")
LOG_CONTRACT = ROOT / "docs/log-events.toml"
V311 = os.environ.get("IOTC_MQTT_V311") == "1"
TOKEN = os.environ.get("IOTC_TOKEN", "softhsm")
BROKER = os.environ.get("IOTC_BROKER", "mosquitto")
SERIAL = "SN-0001"
SERVER_NAMES = ("localhost", "broker.test")

# The device's reconnect delays, short for tests (CONN-3, CONN-9).
BACKOFF_BASE_MS, BACKOFF_MAX_MS, REFUSED_MS = 200, 800, 500

TELEMETRY = f"d2c/{SERIAL}/telemetry"
REPLY = f"d2c/{SERIAL}/reply"
EVENT = f"d2c/{SERIAL}/event"   # the button's presses (app/ref_io.h)
COMMAND = f"c2d/{SERIAL}/cmd"
MAINT = f"c2d/{SERIAL}/maint"  # the reference application's maintenance (REG-15)


def ping(ident: int | str) -> dict:
    """The reference application's ping command (app/ref_commands.h)."""
    return {"do": "ping", "id": ident}


def pong(reply, ident: int | str) -> dict:
    """Check that a reply answers ping(ident): its ID back, and the device's
    uptime in seconds. The reply's body, as a dict."""
    body = reply.json()
    assert body.keys() == {"do", "id", "uptime_s"}, body
    assert body["do"] == "ping" and body["id"] == ident, body
    assert isinstance(body["uptime_s"], int) and body["uptime_s"] >= 0, body
    return body
# iotc-ref with registration and the reconciled model, answers awaited 1 s.
RECONCILING = ("--register", "--reg-ack-timeout", 1000)
REGISTER = f"d2c/{SERIAL}/register"
REGISTER_ACK = f"c2d/{SERIAL}/register/ack"

# The AsyncAPI document's test-broker (client-plan.md, section 8), and the
# cloud's own rule.
ACL = ["pattern write d2c/%u/#", "pattern read c2d/%u/#", "user cloud", "topic readwrite #"]
# The same rules in EMQX's file authorization; what no rule allows is denied.
EMQX_RULES = [
    '{allow, {username, "cloud"}, all, ["#"]}.',
    '{allow, all, publish, ["d2c/${username}/#"]}.',
    '{allow, all, subscribe, ["c2d/${username}/#"]}.',
]

# Limited until released (cloud guide, section 2; CLOUD-7): every device
# may register, report its configuration and its health, and take
# configuration and maintenance; a released one, its whole namespace. The `policy` fixture
# applies them.
LIMITED_ACL = [
    "pattern write d2c/%u/register", "pattern write d2c/%u/cfg/#", "pattern write d2c/%u/fw/get",
    "pattern write d2c/%u/health",
    "pattern read c2d/%u/register/ack", "pattern read c2d/%u/cfg/#", "pattern read c2d/%u/maint",
    "pattern read c2d/%u/fw/#",
    "user cloud", "topic readwrite #",
]  # fmt: skip
LIMITED_EMQX_RULES = [
    '{allow, {username, "cloud"}, all, ["#"]}.',
    '{allow, all, publish, ["d2c/${username}/register", "d2c/${username}/cfg/#", "d2c/${username}/fw/get", '
    '"d2c/${username}/health"]}.',
    '{allow, all, subscribe, ["c2d/${username}/#"]}.',
]


SANITIZER_LOGS = os.environ.get("IOTC_SANITIZER_LOGS")


@pytest.fixture(autouse=True)
def sanitizers() -> Iterator[None]:
    """With the sanitizer build (scripts/check.sh sanitizers), what the
    address, leak and undefined behaviour sanitizers report about the device
    fails the test that ran it. ASAN_OPTIONS and UBSAN_OPTIONS give them
    IOTC_SANITIZER_LOGS, a directory, for a file each. Autouse, so it is
    set up first and torn down last: after the device has stopped, and the
    leak sanitizer has looked at its exit."""
    if not SANITIZER_LOGS:
        yield
        return
    logs = Path(SANITIZER_LOGS)
    before = set(logs.iterdir())
    yield
    reports = sorted(set(logs.iterdir()) - before)
    if reports:
        text = "\n".join(f"--- {r.name}\n" + "\n".join(r.read_text(errors="replace").splitlines()[:60]) for r in reports)
        pytest.fail(f"the sanitizers reported on the device:\n{text}", pytrace=False)


def pytest_report_header() -> str:
    return f"device: {IOTC_REF} (MQTT {'3.1.1' if V311 else '5'}, token: {TOKEN}, broker: {BROKER})"


def pytest_configure(config) -> None:
    config.addinivalue_line("markers", "emqx: also run against EMQX, with IOTC_BROKER=emqx")


def pytest_collection_modifyitems(items) -> None:
    if BROKER == "mosquitto":
        return
    if BROKER != "emqx":
        raise pytest.UsageError(f"IOTC_BROKER={BROKER}: mosquitto or emqx")
    skip = pytest.mark.skip(reason="not run against EMQX (api-design.md, section 27.2)")
    for item in items:
        if item.get_closest_marker("emqx") is None:
            item.add_marker(skip)


@pytest.fixture(scope="session")
def manufacturer() -> SimpleNamespace:
    root = CertificateAuthority("Test Manufacturer Root CA")
    return SimpleNamespace(root=root, idevid_ca=CertificateAuthority("Test Manufacturer IDevID CA", issuer=root))


@pytest.fixture(scope="session")
def server_ca() -> trustme.CA:
    return trustme.CA()


@pytest.fixture(scope="session")
def other_ca() -> trustme.CA:
    return trustme.CA()


@pytest.fixture
def factory(journal, tmp_path, manufacturer) -> Iterator[SimpleNamespace]:
    """The device's token as a factory leaves it, and the IDevID issued for
    it: SoftHSM2, or with IOTC_TOKEN=tpm, tpm2-pkcs11 on a software TPM (the
    harness's TpmToken)."""
    if TOKEN == "tpm":
        with TpmToken(journal, tmp_path / "token") as token:
            yield SimpleNamespace(token=token, idevid=token.provision_idevid(manufacturer.idevid_ca, SERIAL))
    else:
        token = SoftToken(journal, tmp_path / "token")
        yield SimpleNamespace(token=token, idevid=token.provision_idevid(manufacturer.idevid_ca, SERIAL))


@pytest.fixture
def token(factory) -> SoftToken:
    """The device's token."""
    return factory.token


@pytest.fixture
def idevid(factory) -> x509.Certificate:
    """The device's certificate, as its manufacturer knows it."""
    return factory.idevid.certificate


def misused_cert(ca: trustme.CA, kind: str) -> SimpleNamespace:
    """A certificate from the server CA that a TLS server mustn't use:
    "client-only", for TLS clients (extended key usage), or "no-signature",
    whose key may only agree keys (key usage). As trustme's LeafCert has
    them, for the broker fixture."""
    ca_cert = x509.load_pem_x509_certificate(ca.cert_pem.bytes())
    ca_key = load_pem_private_key(ca.private_key_pem.bytes(), None)
    key = ec.generate_private_key(ec.SECP256R1())
    now = datetime.datetime.now(datetime.timezone.utc)
    builder = (x509.CertificateBuilder()
               .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "localhost")]))
               .issuer_name(ca_cert.subject).public_key(key.public_key())
               .serial_number(x509.random_serial_number())
               .not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=1))
               .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
               .add_extension(x509.SubjectAlternativeName([x509.DNSName(n) for n in SERVER_NAMES]), critical=False)
               .add_extension(x509.ExtendedKeyUsage(
                   [ExtendedKeyUsageOID.CLIENT_AUTH if kind == "client-only" else ExtendedKeyUsageOID.SERVER_AUTH]),
                   critical=False)
               .add_extension(x509.KeyUsage(
                   digital_signature=kind != "no-signature", content_commitment=False, key_encipherment=False,
                   data_encipherment=False, key_agreement=kind == "no-signature", key_cert_sign=False,
                   crl_sign=False, encipher_only=False, decipher_only=False), critical=True))  # fmt: skip
    cert = builder.sign(ca_key, hashes.SHA256())
    return SimpleNamespace(
        cert_chain_pems=[trustme.Blob(cert.public_bytes(Encoding.PEM))],
        private_key_pem=trustme.Blob(key.private_bytes(Encoding.PEM, PrivateFormat.PKCS8, NoEncryption())),
    )


@pytest.fixture
def broker_cert(request, server_ca, other_ca) -> trustme.LeafCert | SimpleNamespace:
    """The broker's certificate: valid, or with
    @pytest.mark.parametrize("broker_cert", [...], indirect=True) one from a
    CA the device doesn't trust ("untrusted"), or one not for a TLS server
    ("client-only", "no-signature"), or the second of two gateways'
    ("gw-0002")."""
    kind = getattr(request, "param", "valid")
    if kind == "gw-0002":
        return server_ca.issue_cert("gw-0002.test")
    if kind in ("client-only", "no-signature"):
        return misused_cert(server_ca, kind)
    return {"valid": server_ca, "untrusted": other_ca}[kind].issue_cert(*SERVER_NAMES)


@pytest.fixture
def broker_trusts_device(request) -> bool:
    """False, with indirect parametrisation: the broker doesn't trust the
    manufacturer's root."""
    return getattr(request, "param", True)


def revocation_lists(manufacturer: SimpleNamespace, server_ca: trustme.CA, *revoked: x509.Certificate) -> list[bytes]:
    """The broker's revocation lists, with these IDevIDs revoked: one list
    from each CA whose certificates its clients have, the cloud's and the
    MQTT proxy's too, as Mosquitto refuses a client whose CA has none."""
    server = CertificateAuthority.load(server_ca.cert_pem.bytes(), server_ca.private_key_pem.bytes())
    return [manufacturer.idevid_ca.revocation_list(revoked), server.revocation_list()]


@pytest.fixture
def broker_checks_revocation(request) -> bool:
    """True, with indirect parametrisation: the broker has revocation lists,
    with nothing revoked, which the test can replace. Mosquitto only."""
    return getattr(request, "param", False)


@pytest.fixture
def broker(
    journal, tmp_path, manufacturer, server_ca, broker_cert, broker_trusts_device, broker_checks_revocation,
) -> Iterator[Mosquitto | Emqx]:  # fmt: skip
    workdir = tmp_path / "broker"
    workdir.mkdir()
    broker_cert.cert_chain_pems[0].write_to_path(workdir / "cert.pem")
    broker_cert.private_key_pem.write_to_path(workdir / "key.pem")
    # The cloud's and the MQTT proxy's certificates are the server CA's.
    trusted = server_ca.cert_pem.bytes() + (manufacturer.root.cert_pem if broker_trusts_device else b"")
    (workdir / "clients-ca.pem").write_bytes(trusted)
    if BROKER == "emqx":
        with Emqx(journal, workdir, certfile=workdir / "cert.pem", keyfile=workdir / "key.pem",
                  cafile=workdir / "clients-ca.pem", rules=EMQX_RULES) as emqx:  # fmt: skip
            emqx.start()
            yield emqx
        return
    with Mosquitto(journal, workdir, certfile=workdir / "cert.pem", keyfile=workdir / "key.pem",
                   cafile=workdir / "clients-ca.pem", acl=ACL,
                   revocation_lists=revocation_lists(manufacturer, server_ca) if broker_checks_revocation else None,
                   ) as broker:  # fmt: skip
        broker.start()
        yield broker


def logged(journal, event: str, after: int, timeout: float = 5, **fields) -> Record:
    """The device's first log event with these fields after journal record
    `after`: unlike Device.wait_for_log, which reads on from the last
    event it returned, it can look back to a point the test marked, and
    with 0 to the test's start: the journal holds the tests before it too."""
    test = journal.test_id
    record = journal.wait(
        lambda r: r.test_id == test and r.channel == "device" and r.type == "log.event"
        and r.attributes.get("event") == event
        and all(r.attributes.get(k) == v for k, v in fields.items()),
        after=after, timeout=timeout,
    )  # fmt: skip
    assert record is not None, f"no {event} {fields} after #{after}"
    return record


class Policy:
    """The broker's authorization, as the cloud guide's section 2 sets it:
    every device limited until released. Changed while the broker runs, as
    a cloud changes it, and applied to connections already up: Mosquitto
    by tiny-test-harness's `reload()` (its SIGHUP), EMQX by `emqx ctl conf
    load`."""

    def __init__(self, broker: Mosquitto | Emqx):
        self.broker = broker
        self.released: set[str] = set()
        self._apply()

    def release(self, serial: str = SERIAL) -> None:
        self.released.add(serial)
        self._apply()

    def hold(self, serial: str = SERIAL) -> None:
        self.released.discard(serial)
        self._apply()

    def _apply(self) -> None:
        if isinstance(self.broker, Emqx):
            released = [f'{{allow, {{username, "{s}"}}, publish, ["d2c/{s}/#"]}}.' for s in sorted(self.released)]
            self.broker.set_rules(LIMITED_EMQX_RULES + released)
            return
        lines = list(LIMITED_ACL)
        for s in sorted(self.released):
            lines += [f"user {s}", f"topic write d2c/{s}/#", f"topic read c2d/{s}/#"]
        self.broker.reload(lines)


@pytest.fixture
def policy(broker) -> Policy:
    """The broker's authorization, limited until the test releases the
    device."""
    return Policy(broker)


@pytest.fixture
def cloud(journal, broker, server_ca, other_ca) -> MqttClient:
    """The cloud application, played by the test. It accepts the broker's
    certificate from either CA, as some tests give the broker a bad one."""
    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
    server_ca.configure_trust(context)
    other_ca.configure_trust(context)
    context.check_hostname = False
    server_ca.issue_cert("cloud", common_name="cloud").configure_cert(context)
    with MqttClient(journal, "localhost", broker.port, name="cloud", subscribe=["d2c/#"],
                    ssl_context=context) as client:  # fmt: skip
        yield client


@pytest.fixture
def other_device(journal, tmp_path, broker, manufacturer, server_ca) -> MqttClient:
    """Another device, SN-0002, with an IDevID from the same manufacturer,
    straight to the broker: what a device that has been taken over could
    try. It subscribes to everything; the rules let it read only its own."""
    idevid = manufacturer.idevid_ca.issue_idevid("SN-0002")
    (tmp_path / "other.pem").write_bytes(idevid.chain_pem)
    (tmp_path / "other-key.pem").write_bytes(idevid.key_pem)
    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
    server_ca.configure_trust(context)
    context.check_hostname = False
    context.load_cert_chain(tmp_path / "other.pem", tmp_path / "other-key.pem")
    with MqttClient(journal, "localhost", broker.port, name="other", subscribe=["#"], client_id="SN-0002",
                    ssl_context=context) as client:  # fmt: skip
        yield client


@pytest.fixture
def proxy_tls_max(request) -> ssl.TLSVersion | None:
    """The newest TLS version the MQTT proxy offers the device."""
    return getattr(request, "param", None)


@pytest.fixture
def proxy_cert(server_ca) -> trustme.LeafCert:
    """The MQTT proxy's certificate towards the device."""
    return server_ca.issue_cert(*SERVER_NAMES)


@pytest.fixture
def mqtt_proxy(journal, broker, manufacturer, server_ca, proxy_cert, proxy_tls_max) -> MqttProxy:
    """Ends the device's TLS and checks its chain as the broker would, then
    connects to the broker with a certificate in the device's name, so the
    broker still uses the serial number as the user name."""
    server = ssl.create_default_context(ssl.Purpose.CLIENT_AUTH)
    proxy_cert.configure_cert(server)
    server.load_verify_locations(cadata=manufacturer.root.cert_pem.decode())
    server.verify_mode = ssl.CERT_REQUIRED
    if proxy_tls_max is not None:
        server.maximum_version = proxy_tls_max

    def upstream(certificate: dict | None) -> ssl.SSLContext:
        context = ssl.create_default_context()
        server_ca.configure_trust(context)
        name = (certificate or {}).get("common_name") or "mqtt-proxy"
        server_ca.issue_cert(name, common_name=name).configure_cert(context)
        return context

    with MqttProxy(journal, "localhost", broker.port, name="mqtt", server_context=server,
                   upstream_context=upstream) as proxy:  # fmt: skip
        yield proxy


@pytest.fixture
def link(journal, broker, request) -> TcpProxy:
    """The device's network: to the MQTT proxy if the test uses it, else to
    the broker."""
    port = request.getfixturevalue("mqtt_proxy").port if "mqtt_proxy" in request.fixturenames else broker.port
    with TcpProxy(journal, "127.0.0.1", port, name="link") as proxy:
        yield proxy


@pytest.fixture
def dns(journal) -> DnsServer:
    """The device's own DNS server, which knows broker.test."""
    with DnsServer(journal, {"broker.test": "127.0.0.1"}) as server:
        yield server


class CloudHandler:
    """The cloud's side of registration and configuration, played by the
    test: it reads what the device sends, and answers as the test decides.
    Every message both ways is checked against its schema, so a test can't
    pass on a message the contract doesn't allow; `valid=False` sends one
    on purpose."""

    def __init__(self, cloud: MqttClient):
        self.cloud = cloud
        self.schemas: dict[str, Draft7Validator] = {}

    def check(self, schema: str, payload: dict) -> dict:
        if schema not in self.schemas:
            self.schemas[schema] = payload_validator(schema)
        errors = [e.message for e in self.schemas[schema].iter_errors(payload)]
        assert not errors, f"{schema}: {errors} in {payload}"
        return payload

    def registration(self, timeout: float = 10) -> dict:
        """The device's next registration."""
        return self.check("register.schema.json", self.cloud.wait_for_publish(REGISTER, timeout).json())

    def ack(self, req: str, result: str = "stored", reason: str | None = None, *, valid: bool = True) -> None:
        payload: dict = {"v": 1, "req": req, "result": result}
        payload.update({"reason": reason} if reason is not None else {"time": "2026-12-08T10:00:00Z"})
        if valid:
            self.check("register-ack.schema.json", payload)
        self.cloud.publish(REGISTER_ACK, payload, qos=0)

    def register(self, timeout: float = 10) -> dict:
        """Wait for a registration, and store it."""
        registration = self.registration(timeout)
        self.ack(registration["req"])
        return registration

    def configure(self, domain: str, version: str, settings: dict | bytes, *, valid: bool = True) -> None:
        """Send a domain. bytes go as they are."""
        if isinstance(settings, bytes):
            self.cloud.publish(f"c2d/{SERIAL}/config/{domain}", settings, qos=0)
            return
        payload = {"v": 1, "version": version, "settings": settings}
        if valid:
            self.check("simple/config-domain.schema.json", payload)
            if domain in ("debug", "mqtt"):
                self.check(f"simple/domains/{domain}.schema.json", settings)
        self.cloud.publish(f"c2d/{SERIAL}/config/{domain}", payload, qos=0)

    def enable_telemetry(self, interval_s: int = 1, version: str = "1") -> None:
        """Telemetry is a capability, off until the cloud enables it (CFG-10)."""
        self.configure("telemetry", version, {"enabled": True, "interval_s": interval_s})
        assert self.config_ack("telemetry") == {"v": 1, "version": version, "result": "applied"}

    def config_ack(self, domain: str, timeout: float = 10) -> dict:
        """The device's next acknowledgement of a domain."""
        message = self.cloud.wait_for_publish(f"d2c/{SERIAL}/config/{domain}/ack", timeout)
        return self.check("simple/config-ack.schema.json", message.json())


@pytest.fixture
def handler(cloud) -> CloudHandler:
    return CloudHandler(cloud)


class Device(DutProcess):
    """iotc-ref, or iotc-ref-simple. start() takes extra command-line options.
    Every event it logs is checked against the log contract (LOG-2)."""

    def __init__(self, journal, binary: Path, options: list[str], env: dict[str, str]):
        self.binary = binary
        self.options = options
        super().__init__(journal, [binary, *options], name="device", env=env, contract=LOG_CONTRACT)

    def start(self, *extra: str | int) -> Record:
        self.command = [str(part) for part in (self.binary, *self.options, *extra)]
        return super().start()

    def wait_connected(self, timeout: float = 10) -> None:
        self.wait_for_log("conn.state", state="connected", timeout=timeout)


@pytest.fixture
def device(request, journal, tmp_path, token, link, server_ca) -> Device:
    anchor = tmp_path / "server-root.der"
    anchor.write_bytes(x509.load_pem_x509_certificate(server_ca.cert_pem.bytes()).public_bytes(Encoding.DER))
    options = [
        "--host", "localhost", "--port", str(link.port), "--ca", str(anchor),
        "--module", token.module, "--token", token.label, "--key", "idevid", "--pin-file", str(token.pin_file),
        "--backoff-base", str(BACKOFF_BASE_MS), "--backoff-max", str(BACKOFF_MAX_MS),
        "--backoff-refused", str(REFUSED_MS),
    ]  # fmt: skip
    if not V311:
        options += ["--session-expiry", "3600"]  # a session that outlives the connection, as 3.1.1's
    binary = IOTC_REF_SIMPLE if request.node.path.parent.name == "simple" else IOTC_REF
    if not binary.exists():
        pytest.fail(f"{binary} not built: cmake --build --preset gcc")
    journal.set_dut(SERIAL)  # records name the device by its IDevID's serial number (harness DEV-7)
    try:
        with Device(journal, binary, options, token.env) as process:
            yield process
    finally:
        journal.set_dut(None)

