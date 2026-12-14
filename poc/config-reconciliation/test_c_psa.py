"""The C spike's PSA hooks (c/recon_psa.c) against Python's: the same
hashes, and the same answers from the P-256 licence verifier. Built on
the host against the client's build of Mbed TLS (build/gcc), or skipped."""

import os
import subprocess

import pytest

import dcbor
from cdevice import BUILD, HEADERS, RECON, SRC, WARNINGS
from recon import LicensingServer, h, verify_licence

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
CRYPTO = os.path.join(ROOT, "build", "gcc", "mbedtls", "tf-psa-crypto", "core", "libtfpsacrypto.a")
TF = os.path.join(ROOT, "third_party", "mbedtls", "tf-psa-crypto")
CONFIG = os.path.join(ROOT, "src", "tls", "config", "test", "tf-psa-crypto-user.h")
RESULTS = ["ok", "not allowed", "clock", "domain", "signature", "device", "expired"]


@pytest.fixture(scope="module")
def psa_check():
    if not os.path.exists(CRYPTO):
        pytest.skip("no host build of Mbed TLS: scripts/podman.sh cmake --build --preset gcc")
    os.makedirs(BUILD, exist_ok=True)
    exe = os.path.join(BUILD, "psa_check")
    subprocess.run(["gcc", "-std=c99", "-O1", *WARNINGS, f'-DTF_PSA_CRYPTO_USER_CONFIG_FILE="{CONFIG}"',
                    "-I", HEADERS, "-I", os.path.join(TF, "include"), "-I", os.path.join(TF, "drivers", "builtin",
                                                                                     "include"),
                    "-I", os.path.join(ROOT, "third_party", "mbedtls", "include"),
                    "-o", exe, *(os.path.join(SRC, f) for f in ("psa_check.c", "psa_stubs.c")),
                    *(os.path.join(RECON, f) for f in ("recon_psa.c", "recon_cbor.c")),
                    CRYPTO], check=True)

    def run(*args):
        return subprocess.run([exe, *map(str, args)], check=True, capture_output=True, text=True).stdout.strip()
    return run


@pytest.mark.parametrize("content", [b"", dcbor.encode({}), dcbor.encode({"level": 3}), bytes(range(256)) * 9],
                         ids=["nothing", "the empty domain", "a domain", "2,304 bytes"])
def test_the_hash_is_pythons(psa_check, content):
    assert psa_check("hash", content.hex()) == h(content).hex()



SERVER = LicensingServer()
NOW = 1_800_000_000
CASES = {
    "valid": (SERVER.issue("lic-7", "SN-1", ["debug", "fwd"], NOW + 60), "SN-1", "debug", NOW),
    "another device": (SERVER.issue("lic-7", "SN-2", ["debug"], NOW + 60), "SN-1", "debug", NOW),
    "a domain not listed": (SERVER.issue("lic-7", "SN-1", ["fwd"], NOW + 60), "SN-1", "debug", NOW),
    "expired": (SERVER.issue("lic-7", "SN-1", ["debug"], NOW - 1), "SN-1", "debug", NOW),
    "another server": (LicensingServer().issue("lic-7", "SN-1", ["debug"], NOW + 60), "SN-1", "debug", NOW),
    "a body changed": (dcbor.encode({**dcbor.decode(SERVER.issue("lic-7", "SN-1", ["debug"], NOW + 60)),
                                     "body": dcbor.encode({"id": "lic-7", "device": "SN-1",
                                                           "domains": ["debug", "mqtt"], "not_after": NOW + 60})}),
                       "SN-1", "debug", NOW),
    "not CBOR": (b"\xff\x00", "SN-1", "debug", NOW),
}


@pytest.mark.parametrize("case", CASES)
def test_the_p256_verifier_answers_as_pythons(psa_check, case):
    licence, serial, domain, now = CASES[case]
    body, why = verify_licence(SERVER.public, licence, serial, domain, now)
    got = psa_check("verify", SERVER.point().hex(), licence.hex(), serial, domain, now).split(" ")
    assert RESULTS[int(got[0])] == why
    if body:
        assert got[1] == body["id"]
