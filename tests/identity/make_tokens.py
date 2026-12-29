#!/usr/bin/env python3
"""SoftHSM2 tokens for the identity's unit tests (tests/unit/test_identity.c).

Each token is left as a factory leaves a device, the way tiny-test-harness's
SoftToken.provision_idevid() does: a P-256 key pair generated in the token,
an IEEE 802.1AR IDevID issued for it (ID-7: a serialNumber in the subject,
HardwareModuleName in subjectAltName, no expiry), stored with the key's
label and CKA_ID, and the CA certificates below the root labelled
"<key>-ca", "<key>-ca-2". Other tokens break one thing each.

    make_tokens.py OUT_DIR

writes OUT_DIR/softhsm2.conf, OUT_DIR/tokens/, and OUT_DIR/root.der, the
manufacturer's root, which the TLS tests' server trusts. Every token's user
PIN is 1234.

OUT_DIR/areas/ has the same tokens for the software token on PSA
(pal/freertos/token), one provisioning area each, as a factory would leave
it on a device without a secure element: the key is made here, on the
host, since the token has no storage to make it in (api-design.md,
section 17, decision 2).

For the TLS tests' server (tests/unit/tls_server.c), OUT_DIR/server/:
server-root.der, the root the client trusts, and other-root.der, one it
doesn't; key.der, the server's key (PKCS#8); and its certificates, each
for DNS name broker.test unless said: ok.der, other-name.der
(other.test), untrusted.der (from other-root), expired.der (2020 to 2021)
and future.der (2030 to 2040). For the chain and the name (TLS-4):
- server-ca.der, an intermediate CA below server-root, and via-ca.der,
  from it;
- leaf-issued.der, issued by other-name.der, which isn't a CA;
- impostor.der, from a root with server-root's name but another key;
- wildcard.der, for *.test;
- nul.der, for "broker.test", a NUL and ".other.test", as one name;
- no-san.der, with broker.test as its common name only;
- gateway.der, as a gateway's IDevID may be: a hardware module's name
  first, then the DNS name gw-0001.test.

The "two-serials" token's IDevID has two serialNumbers in its subject
(REG-2).
"""
import datetime
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import NameOID

# The areas' format, shared with the firmware tests.
_spec = importlib.util.spec_from_file_location(
    "area", os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "firmware", "area.py"))
area = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(area)

MODULE = "/usr/lib/softhsm/libsofthsm2.so"
PIN = "1234"
SERIAL = "SX100-000300"
KEY = "idevid"
# The TLS Certificate message's limit and overhead with TLS 1.3, as
# src/identity/identity.c counts it: 8 bytes, then 5 per certificate.
OUT_CONTENT_LEN = 2048
HARDWARE_MODULE_NAME = x509.ObjectIdentifier("1.3.6.1.5.5.7.8.4")
HW_TYPE = "1.3.6.1.4.1.55555.1.1"          # a test hardware type
PADDING = x509.ObjectIdentifier("1.3.6.1.4.1.55555.2")   # a test extension, to set a size
NOT_BEFORE = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc)
NO_EXPIRY = datetime.datetime(9999, 12, 31, 23, 59, 59, tzinfo=datetime.timezone.utc)


def run(*args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)


def der_oid(dotted):
    parts = [int(p) for p in dotted.split(".")]
    body = bytes([40 * parts[0] + parts[1]])
    for p in parts[2:]:
        chunk = [p & 0x7F]
        p >>= 7
        while p:
            chunk.append(0x80 | (p & 0x7F))
            p >>= 7
        body += bytes(reversed(chunk))
    return b"\x06" + bytes([len(body)]) + body


def hardware_module_name(serial):
    """HardwareModuleName ::= SEQUENCE { hwType OID, hwSerialNum OCTET STRING } (RFC 4108)."""
    body = der_oid(HW_TYPE) + b"\x04" + bytes([len(serial)]) + serial.encode()
    return b"\x30" + bytes([len(body)]) + body


def name(cn, serial=None, extra_serial=None):
    attrs = [x509.NameAttribute(NameOID.ORGANIZATION_NAME, "Test Manufacturer"),
             x509.NameAttribute(NameOID.COMMON_NAME, cn)]
    for s in (serial, extra_serial):
        if s is not None:
            attrs.append(x509.NameAttribute(NameOID.SERIAL_NUMBER, s))
    return x509.Name(attrs)


def ca_cert(subject, key, issuer=None, issuer_key=None):
    issuer = issuer or subject
    issuer_key = issuer_key or key
    builder = (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer)
               .public_key(key.public_key()).serial_number(x509.random_serial_number())
               .not_valid_before(NOT_BEFORE).not_valid_after(NO_EXPIRY)
               .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
               .add_extension(x509.KeyUsage(digital_signature=False, content_commitment=False,
                                            key_encipherment=False, data_encipherment=False,
                                            key_agreement=False, key_cert_sign=True, crl_sign=True,
                                            encipher_only=False, decipher_only=False), critical=True)
               # Strict verifiers want it (spike, finding 1).
               .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False))
    return builder.sign(issuer_key, hashes.SHA256())


def idevid_cert(public_key, issuer, issuer_key, serial=SERIAL, padding=0, extra_serial=None):
    subject = name("Test Device", serial, extra_serial)
    builder = (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer.subject)
               .public_key(public_key).serial_number(x509.random_serial_number())
               .not_valid_before(NOT_BEFORE).not_valid_after(NO_EXPIRY)
               .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
               .add_extension(x509.KeyUsage(digital_signature=True, content_commitment=False,
                                            key_encipherment=False, data_encipherment=False,
                                            key_agreement=False, key_cert_sign=False, crl_sign=False,
                                            encipher_only=False, decipher_only=False), critical=True)
               .add_extension(x509.SubjectAlternativeName([x509.OtherName(
                   HARDWARE_MODULE_NAME, hardware_module_name(serial or "none"))]), critical=False)
               .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(issuer_key.public_key()),
                              critical=False))
    if padding:
        builder = builder.add_extension(x509.UnrecognizedExtension(PADDING, b"\x00" * padding), critical=False)
    return builder.sign(issuer_key, hashes.SHA256())


class Token:
    def __init__(self, out, label, curve="EC:prime256v1"):
        self.label = label
        run("softhsm2-util", "--init-token", "--free", "--label", label, "--pin", PIN, "--so-pin", "5678")
        self.p11 = ["pkcs11-tool", "--module", MODULE, "--token-label", label, "--login", "--pin", PIN]
        run(*self.p11, "--keypairgen", "--key-type", curve, "--label", KEY, "--id", "01")
        pub = os.path.join(out, "pub.der")
        run(*self.p11, "--read-object", "--type", "pubkey", "--label", KEY, "-o", pub)
        with open(pub, "rb") as f:
            self.public_key = serialization.load_der_public_key(f.read())
        self.tmp = out

    def write(self, cert, label, with_id=False):
        path = os.path.join(self.tmp, "cert.der")
        with open(path, "wb") as f:
            f.write(cert.public_bytes(serialization.Encoding.DER))
        run(*self.p11, "--write-object", path, "--type", "cert", "--label", label, *(["--id", "01"] if with_id else []))

    def close(self):
        pass


class AreaToken:
    """The same token as a provisioning area for the software token."""

    CURVES = {"EC:prime256v1": (ec.SECP256R1(), 32), "EC:secp384r1": (ec.SECP384R1(), 48)}

    def __init__(self, out, label, curve="EC:prime256v1"):
        named, self.size = self.CURVES[curve]
        self.key = ec.generate_private_key(named)
        self.public_key = self.key.public_key()
        self.path = os.path.join(out, "areas", label + ".area")
        scalar = self.key.private_numbers().private_value.to_bytes(self.size, "big")
        self.items = [(area.TOKEN_LABEL, label), (area.TOKEN_PIN, PIN),
                      (area.TOKEN_KEY, area.token_object(KEY, scalar))]

    def write(self, cert, label, with_id=False):
        self.items.append((area.TOKEN_CERT, area.token_object(label, cert.public_bytes(serialization.Encoding.DER))))

    def close(self):
        with open(self.path, "wb") as f:
            f.write(area.encode(area.TOKEN_MAGIC, self.items))


def server_cert(public_key, issuer, issuer_key, dns="broker.test", san=None,
                not_before=NOT_BEFORE, not_after=datetime.datetime(2036, 1, 1, tzinfo=datetime.timezone.utc)):
    """For the DNS name dns, or with san, a list of names, for those: an empty
    one leaves the extension out."""
    san = [x509.DNSName(dns)] if san is None else san
    builder = (x509.CertificateBuilder().subject_name(name(dns)).issuer_name(issuer.subject)
               .public_key(public_key).serial_number(x509.random_serial_number())
               .not_valid_before(not_before).not_valid_after(not_after)
               .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
               .add_extension(x509.ExtendedKeyUsage([x509.oid.ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
               .add_extension(x509.AuthorityKeyIdentifier.from_issuer_public_key(issuer_key.public_key()),
                              critical=False))
    if san:
        builder = builder.add_extension(x509.SubjectAlternativeName(san), critical=False)
    return builder.sign(issuer_key, hashes.SHA256())


def write_der(path, cert):
    with open(path, "wb") as f:
        f.write(cert.public_bytes(serialization.Encoding.DER))


def servers(out):
    """The TLS tests' server side: its roots, its key and its certificates."""
    d = os.path.join(out, "server")
    os.makedirs(d)
    root_key = ec.generate_private_key(ec.SECP256R1())
    root = ca_cert(name("Test Cloud Root"), root_key)
    other_key = ec.generate_private_key(ec.SECP256R1())
    other = ca_cert(name("Other Root"), other_key)
    key = ec.generate_private_key(ec.SECP256R1())
    utc = datetime.timezone.utc
    write_der(os.path.join(d, "server-root.der"), root)
    write_der(os.path.join(d, "other-root.der"), other)
    with open(os.path.join(d, "key.der"), "wb") as f:
        f.write(key.private_bytes(serialization.Encoding.DER, serialization.PrivateFormat.PKCS8,
                                  serialization.NoEncryption()))
    pub = key.public_key()
    write_der(os.path.join(d, "ok.der"), server_cert(pub, root, root_key))
    write_der(os.path.join(d, "other-name.der"), server_cert(pub, root, root_key, dns="other.test"))
    write_der(os.path.join(d, "untrusted.der"), server_cert(pub, other, other_key))
    write_der(os.path.join(d, "expired.der"), server_cert(pub, root, root_key,
                                                          not_before=datetime.datetime(2020, 1, 1, tzinfo=utc),
                                                          not_after=datetime.datetime(2021, 1, 1, tzinfo=utc)))
    write_der(os.path.join(d, "future.der"), server_cert(pub, root, root_key,
                                                         not_before=datetime.datetime(2030, 1, 1, tzinfo=utc),
                                                         not_after=datetime.datetime(2040, 1, 1, tzinfo=utc)))

    # The chain and the name (TLS-4).
    ca_key = ec.generate_private_key(ec.SECP256R1())
    ca = ca_cert(name("Test Cloud Server CA"), ca_key, root.subject, root_key)
    write_der(os.path.join(d, "server-ca.der"), ca)
    write_der(os.path.join(d, "via-ca.der"), server_cert(pub, ca, ca_key))
    # A certificate for another name, used as if it were a CA: the server's
    # key signs, as other-name.der is for the same key.
    with open(os.path.join(d, "other-name.der"), "rb") as f:
        other_name = x509.load_der_x509_certificate(f.read())
    write_der(os.path.join(d, "leaf-issued.der"), server_cert(pub, other_name, key))
    impostor_key = ec.generate_private_key(ec.SECP256R1())
    impostor = ca_cert(name("Test Cloud Root"), impostor_key)
    write_der(os.path.join(d, "impostor.der"), server_cert(pub, impostor, impostor_key))
    write_der(os.path.join(d, "wildcard.der"), server_cert(pub, root, root_key, dns="*.test"))
    write_der(os.path.join(d, "nul.der"), server_cert(pub, root, root_key, san=[x509.DNSName("broker.test\0.other.test")]))
    write_der(os.path.join(d, "no-san.der"), server_cert(pub, root, root_key, san=[]))
    write_der(os.path.join(d, "gateway.der"), server_cert(pub, root, root_key, dns="GW-0001", san=[
        x509.OtherName(HARDWARE_MODULE_NAME, hardware_module_name("GW-0001")), x509.DNSName("gw-0001.test")]))


def message_len(certs):
    return 8 + sum(5 + len(c.public_bytes(serialization.Encoding.DER)) for c in certs)


def padded_idevid(public_key, ca, ca_key, target):
    """An IDevID whose Certificate message with ca is exactly target bytes.
    ECDSA signatures vary by a byte or two, so sign until it fits."""
    pad = 0
    for _ in range(200):
        cert = idevid_cert(public_key, ca, ca_key, padding=pad)
        diff = target - message_len([cert, ca])
        if diff == 0:
            return cert
        pad = max(1, pad + diff) if pad + diff > 0 else 1
    raise SystemExit("couldn't pad the IDevID to %d bytes" % target)


def main(out):
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(os.path.join(out, "tokens"))
    os.makedirs(os.path.join(out, "areas"))
    conf = os.path.join(out, "softhsm2.conf")
    with open(conf, "w") as f:
        f.write("directories.tokendir = %s\nobjectstore.backend = file\nlog.level = ERROR\n"
                % os.path.join(out, "tokens"))
    os.environ["SOFTHSM2_CONF"] = conf
    tmp = tempfile.mkdtemp(dir=out)

    root_key = ec.generate_private_key(ec.SECP256R1())
    root = ca_cert(name("Test Manufacturer Root"), root_key)
    ca_key = ec.generate_private_key(ec.SECP256R1())
    ca = ca_cert(name("Test Manufacturer IDevID CA"), ca_key, root.subject, root_key)
    ca2_key = ec.generate_private_key(ec.SECP256R1())
    ca2 = ca_cert(name("Test Manufacturer IDevID CA 2"), ca2_key, ca.subject, ca_key)
    with open(os.path.join(out, "root.der"), "wb") as f:
        f.write(root.public_bytes(serialization.Encoding.DER))

    def make(label, fill, curve="EC:prime256v1"):
        """The token in SoftHSM and as an area, each with its own key."""
        for kind in (Token, AreaToken):
            t = kind(out if kind is AreaToken else tmp, label, curve)
            fill(t)
            t.close()

    def factory(label, curve="EC:prime256v1", **kw):
        def fill(t):
            t.write(idevid_cert(t.public_key, ca, ca_key, **kw), KEY, with_id=True)
            t.write(ca, KEY + "-ca")
        make(label, fill, curve)

    def two_cas(t):
        t.write(idevid_cert(t.public_key, ca2, ca2_key), KEY, with_id=True)
        t.write(ca2, KEY + "-ca")
        t.write(ca, KEY + "-ca-2")

    other = ec.generate_private_key(ec.SECP256R1())

    def padded(target):
        def fill(t):
            t.write(padded_idevid(t.public_key, ca, ca_key, target), KEY, with_id=True)
            t.write(ca, KEY + "-ca")
        return fill

    factory("ok")
    make("two-cas", two_cas)
    make("no-ca", lambda t: t.write(idevid_cert(t.public_key, ca, ca_key), KEY, with_id=True))
    factory("p384", curve="EC:secp384r1")
    make("mismatch", lambda t: t.write(idevid_cert(other.public_key(), ca, ca_key), KEY, with_id=True))
    factory("no-serial", serial=None)
    factory("bad-serial", serial="SX100/300")
    factory("two-serials", extra_serial="SX100-000301")
    make("fits", padded(OUT_CONTENT_LEN))
    make("too-large", padded(OUT_CONTENT_LEN + 1))
    shutil.rmtree(tmp)
    servers(out)


if __name__ == "__main__":
    main(sys.argv[1])
