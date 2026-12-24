"""The largest certificates the client is documented to hold, for the memory
tests on Linux and in QEMU (docs/memory.md, section 2): a server's as large
as a real cloud's, and the device's own as large as its send buffer takes.

A certificate gets its size from an extension that nobody reads, as a real
one does from its transparency records. The CA that issued it signs it again.
"""

from __future__ import annotations

import ssl
import tempfile
from pathlib import Path

import trustme
from cryptography import x509
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.serialization import Encoding, load_pem_private_key
from tiny_test_harness.pki import CertificateAuthority, Issued

FILLER = x509.ObjectIdentifier("2.999.1")  # an example OID; not critical, so a reader skips it

# AWS IoT Core's certificates on P-256, read from its endpoint in eu-west-1 on
# 2026-12-24: the server's own, and Amazon's intermediate CA.
CLOUD_LEAF, CLOUD_INTERMEDIATE = 1140, 727
# So large that the pool can't hold them, but the handshake message can (16 KiB).
OVERSIZED_LEAF, OVERSIZED_INTERMEDIATE = 8000, 4000
CLOUD_NAMES = ("*.iot.eu-west-1.amazonaws.com", "iot.eu-west-1.amazonaws.com", "*.iot.eu-west-1.api.aws")
# Three certificates that fill the device's Certificate message in TLS 1.3 to
# its limit, Mbed TLS's send buffer: 8 bytes, and 5 for each certificate (ID-12).
MESSAGE_LIMIT = 2048
DEVICE_CERTIFICATES = MESSAGE_LIMIT - 8 - 3 * 5


def der(cert: x509.Certificate) -> bytes:
    return cert.public_bytes(Encoding.DER)


def resized(cert: x509.Certificate, issuer_key, size: int) -> x509.Certificate:
    """The certificate with exactly `size` bytes of DER."""
    fill = size - len(der(cert)) - 20
    for _ in range(200):  # an ECDSA signature's DER is 70 to 72 bytes, each time another
        builder = (x509.CertificateBuilder().subject_name(cert.subject).issuer_name(cert.issuer)
                   .public_key(cert.public_key()).serial_number(x509.random_serial_number())
                   .not_valid_before(cert.not_valid_before_utc).not_valid_after(cert.not_valid_after_utc))  # fmt: skip
        for e in cert.extensions:
            builder = builder.add_extension(e.value, critical=e.critical)
        made = builder.add_extension(x509.UnrecognizedExtension(FILLER, bytes(fill)), critical=False).sign(
            issuer_key, hashes.SHA256())  # fmt: skip
        if len(der(made)) == size:
            return made
        fill += size - len(der(made))
    raise ValueError(f"can't make it {size} bytes, from {len(der(cert))}")


class CloudCert:
    """A server's certificate, with an intermediate CA under `root`, as large
    as AWS's or of the sizes given; configure_cert() as trustme's."""

    def __init__(self, root: trustme.CA, *names: str, leaf_size: int = CLOUD_LEAF, ca_size: int = CLOUD_INTERMEDIATE):
        ca = root.create_child_ca()
        leaf = ca.issue_cert(*names, *CLOUD_NAMES)
        ca_key, root_key = (load_pem_private_key(c.private_key_pem.bytes(), None) for c in (ca, root))
        own = resized(x509.load_pem_x509_certificate(leaf.cert_chain_pems[0].bytes()), ca_key, leaf_size)
        above = resized(x509.load_pem_x509_certificate(ca.cert_pem.bytes()), root_key, ca_size)
        self.pem = leaf.private_key_pem.bytes() + b"".join(c.public_bytes(Encoding.PEM) for c in (own, above))

    def configure_cert(self, context: ssl.SSLContext) -> None:
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "cloud.pem"
            path.write_bytes(self.pem)
            context.load_cert_chain(path)


class LargestIdevids:
    """Issues IDevIDs under one more CA than `issuer`, with certificates that
    together just fit the device's send buffer."""

    def __init__(self, issuer: CertificateAuthority):
        self.ca = CertificateAuthority("Test Manufacturer Issuing CA", issuer=issuer)

    def issue_idevid(self, serial_number: str, **issue) -> Issued:
        issued = self.ca.issue_idevid(serial_number, **issue)
        own, *cas, root = x509.load_pem_x509_certificates(issued.chain_pem)
        own = resized(own, self.ca._key, DEVICE_CERTIFICATES - sum(len(der(c)) for c in cas))
        return Issued(b"".join(c.public_bytes(Encoding.PEM) for c in (own, *cas, root)), issued.key_pem)
