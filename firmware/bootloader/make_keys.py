#!/usr/bin/env python3
"""The public keys that the boot loader accepts, as C (docs/api-design.md, 40.9).

    make_keys.py OUT_DIR [PUBLIC.pem ...]

With keys named, such as a product's release key and its spare, whose private
halves stay in their HSM or token: those. With none, for development and the
tests: a pair of new ones, OUT_DIR/release.pem and OUT_DIR/spare.pem, made
once for each build folder. The repository holds no key.
"""

import pathlib
import sys

from cryptography.hazmat.primitives import serialization as ser
from cryptography.hazmat.primitives.asymmetric import ec


def public(path: pathlib.Path) -> bytes:
    pem = path.read_bytes()
    key = ser.load_pem_private_key(pem, None).public_key() if b"PRIVATE" in pem else ser.load_pem_public_key(pem)
    if not isinstance(key, ec.EllipticCurvePublicKey) or not isinstance(key.curve, ec.SECP256R1):
        sys.exit(f"{path}: not a P-256 key")
    return key.public_bytes(ser.Encoding.DER, ser.PublicFormat.SubjectPublicKeyInfo)


def main(out: pathlib.Path, pems: list[pathlib.Path]) -> None:
    out.mkdir(parents=True, exist_ok=True)
    if not pems:
        pems = [out / "release.pem", out / "spare.pem"]
        for pem in pems:
            if not pem.exists():
                pem.write_bytes(ec.generate_private_key(ec.SECP256R1()).private_bytes(
                    ser.Encoding.PEM, ser.PrivateFormat.PKCS8, ser.NoEncryption()))  # fmt: skip
                pem.chmod(0o600)
    lines = ["/* Made by firmware/bootloader/make_keys.py. */", '#include "bootutil/sign_key.h"', ""]
    for n, pem in enumerate(pems):
        der = public(pem)
        lines += [f"static const unsigned char key{n}[] = {{ {', '.join(map(str, der))} }};",
                  f"static const unsigned int key{n}_len = sizeof(key{n});"]  # fmt: skip
    entries = ", ".join(f"{{ key{n}, &key{n}_len }}" for n in range(len(pems)))
    lines += [f"const struct bootutil_key bootutil_keys[] = {{ {entries} }};",
              f"const int bootutil_key_cnt = {len(pems)};", ""]  # fmt: skip
    text = "\n".join(lines)
    c = out / "boot_keys.c"
    if not c.exists() or c.read_text() != text:
        c.write_text(text)


if __name__ == "__main__":
    main(pathlib.Path(sys.argv[1]), [pathlib.Path(p) for p in sys.argv[2:]])
