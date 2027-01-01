#!/usr/bin/env python3
"""The CAs of the server that a firmware's image brings, as C (docs/api-design.md,
section 67).

    make_cas.py OUT.c [CA ...]      the certificates, PEM or DER; none: an empty list
    make_cas.py --test DIR          TEST ONLY: CAs of this build's own, with their keys

What is no CA's certificate, or is there twice, stops the build: the firmware
would only say so on a device, or not at all. The repository holds no key.
"""

import datetime
import pathlib
import sys

from cryptography import x509
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives import serialization as ser
from cryptography.hazmat.primitives.asymmetric import ec

MAX_CAS = 4  # FW_CAS_MAX in app/freertos/fw_cas.h
TEST_CAS = ("first", "second", "other")


def read(path: pathlib.Path) -> list[x509.Certificate]:
    try:
        data = path.read_bytes()
        if b"-----BEGIN" in data:
            return x509.load_pem_x509_certificates(data)
        return [x509.load_der_x509_certificate(data)]
    except (OSError, ValueError) as error:
        sys.exit(f"{path}: no certificate: {error}")


def check(path: pathlib.Path, cert: x509.Certificate) -> bytes:
    try:
        ca = cert.extensions.get_extension_for_class(x509.BasicConstraints).value.ca
    except x509.ExtensionNotFound:
        ca = False
    try:
        signs = cert.extensions.get_extension_for_class(x509.KeyUsage).value.key_cert_sign
    except x509.ExtensionNotFound:
        signs = True  # a key without limits
    if not ca or not signs:
        sys.exit(f"{path}: {cert.subject.rfc4514_string()} is not a CA's certificate")
    return cert.public_bytes(ser.Encoding.DER)


def source(paths: list[pathlib.Path]) -> str:
    cas = [(cert, check(path, cert)) for path in paths for cert in read(path)]
    if len({der for _, der in cas}) != len(cas):
        sys.exit("a CA is there twice")
    if len(cas) > MAX_CAS:
        sys.exit(f"{len(cas)} CAs: a firmware takes {MAX_CAS} at most")
    lines = ["/* Made by firmware/make_cas.py. */", '#include "fw_cas.h"', ""]
    for n, (cert, der) in enumerate(cas):
        lines += [f"/* SHA-256 {cert.fingerprint(hashes.SHA256()).hex()} */",
                  f"static const unsigned char ca{n}[] = {{ {', '.join(map(str, der))} }};"]  # fmt: skip
    entries = ", ".join(f"{{ ca{n}, sizeof(ca{n}) }}" for n in range(len(cas))) or "{ NULL, 0 }"
    return "\n".join([*lines, f"const iotc_blob_t fw_cas[FW_CAS_MAX] = {{ {entries} }};",
                      f"const size_t fw_cas_count = {len(cas)};", ""])  # fmt: skip


def write(path: pathlib.Path, text: str) -> None:
    """Only what changed, so that nothing is built again for nothing."""
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def make_test_cas(out: pathlib.Path) -> None:
    """Made once for each build folder, as the boot loader's keys are."""
    out.mkdir(parents=True, exist_ok=True)
    for name in TEST_CAS:
        pem = out / f"{name}.pem"
        if pem.exists():
            continue
        key = ec.generate_private_key(ec.SECP256R1())
        subject = x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, f"TEST ONLY: server CA, {name}")])
        now = datetime.datetime.now(datetime.UTC)
        usage = x509.KeyUsage(digital_signature=False, content_commitment=False, key_encipherment=False,
                              data_encipherment=False, key_agreement=False, key_cert_sign=True, crl_sign=True,
                              encipher_only=False, decipher_only=False)  # fmt: skip
        cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(subject).public_key(key.public_key())
                .serial_number(x509.random_serial_number())
                .not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=3650))
                .add_extension(x509.BasicConstraints(ca=True, path_length=None), critical=True)
                .add_extension(usage, critical=True)
                .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), critical=False)
                .sign(key, hashes.SHA256()))  # fmt: skip
        secret = out / f"{name}-key.pem"
        secret.write_bytes(key.private_bytes(ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()))
        secret.chmod(0o600)
        pem.write_bytes(cert.public_bytes(ser.Encoding.PEM))


if __name__ == "__main__":
    if sys.argv[1] == "--test":
        make_test_cas(pathlib.Path(sys.argv[2]))
    else:
        write(pathlib.Path(sys.argv[1]), source([pathlib.Path(p) for p in sys.argv[2:]]))
