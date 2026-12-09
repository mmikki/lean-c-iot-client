"""A tpm2-pkcs11 token on a software TPM, for the system tests: the
Raspberry Pi's key store (requirements, section 7) without the Pi (R-5).

    swtpm (TPM 2.0) <- tpm2-abrmd (resource manager) <- tpm2-pkcs11 <- iotc-ref
                       on a private D-Bus session bus

Each test gets its own TPM, bus and token store. tpm2-abrmd stands in for
the kernel's resource manager, /dev/tpmrm0 on the Pi: without one, the
TPM's few object slots fill up, and only one process can use the TPM at a
time.

TpmToken is a tiny_test_harness SoftToken with a different token below it:
the harness's helper lists the objects and writes the certificates. Only
the key is generated here, as tpm2-pkcs11 1.9 creates every EC key able to
decrypt as well as sign, and refuses a template that says otherwise. Its
error names CKA_VERIFY, not the attributes that differ. So the key is
generated with CKA_ENCRYPT and CKA_DECRYPT, which the client never uses.

Run as a script, it is the subprocess that generates the key: a PKCS#11
library reads its configuration once per process.
"""

from __future__ import annotations

import json
import os
import secrets
import shutil
import socket
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

from tiny_test_harness.channel import Channel
from tiny_test_harness.journal import HarnessError, Journal
from tiny_test_harness.pkcs11 import SoftToken

MODULES = (
    "/usr/lib/x86_64-linux-gnu/pkcs11/libtpm2_pkcs11.so",
    "/usr/lib/aarch64-linux-gnu/pkcs11/libtpm2_pkcs11.so",
    "/usr/lib/pkcs11/libtpm2_pkcs11.so",
)
START_TIMEOUT = 10.0
HELPER_TIMEOUT = 30.0


def find_module() -> str:
    for path in MODULES:
        if Path(path).exists():
            return path
    raise RuntimeError("tpm2-pkcs11 is not installed (libtpm2_pkcs11.so not found)")


def _free_port_pair() -> int:
    """A TCP port whose next port is free too: swtpm's TCTI takes the
    control channel on port + 1."""
    for _ in range(100):
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        if port >= 65535:
            continue
        with socket.socket() as other:
            try:
                other.bind(("127.0.0.1", port + 1))
            except OSError:
                continue
        return port
    raise RuntimeError("no free pair of TCP ports for swtpm")


class TpmToken(SoftToken):
    """A tpm2-pkcs11 token on its own swtpm, for one test. Use it as a
    context manager: leaving it stops the TPM and its resource manager."""

    def __init__(self, journal: Journal, workdir: str | Path, *, label: str = "device", name: str = "token"):
        Channel.__init__(self, journal, name)  # not SoftToken's: no SoftHSM2 here
        self.workdir = Path(workdir)
        self.module = find_module()
        self.label = label
        self._processes: list[subprocess.Popen] = []
        for tool in ("swtpm", "tpm2-abrmd", "dbus-daemon", "tpm2_ptool"):
            if shutil.which(tool) is None:
                raise HarnessError(f"{tool} is not installed")
        state, self.store = self.workdir / "tpm-state", self.workdir / "store"
        state.mkdir(parents=True, exist_ok=True)
        self.store.mkdir(exist_ok=True)

        self.pin = secrets.token_hex(8)
        so_pin = secrets.token_hex(8)
        journal.add_secret(self.pin, "token PIN")
        journal.add_secret(so_pin, "token SO PIN")
        self.pin_file = self.workdir / "pin"
        self.pin_file.write_text(self.pin)
        os.chmod(self.pin_file, 0o600)

        try:
            port = _free_port_pair()
            self._spawn(
                ["swtpm", "socket", "--tpm2", "--tpmstate", f"dir={state}",
                 "--server", f"type=tcp,port={port},bindaddr=127.0.0.1",
                 "--ctrl", f"type=tcp,port={port + 1},bindaddr=127.0.0.1",
                 "--flags", "not-need-init,startup-clear"],
            )  # fmt: skip
            bus = self.workdir / "bus"
            self.bus_address = f"unix:path={bus}"
            self._spawn(["dbus-daemon", "--session", "--nofork", f"--address={self.bus_address}"])
            self._await(bus.exists, "the D-Bus session bus")
            bus_name = f"com.intel.tss2.Tabrmd.t{secrets.token_hex(4)}"
            abrmd = ["tpm2-abrmd", "--session", f"--dbus-name={bus_name}",
                     f"--tcti=swtpm:host=127.0.0.1,port={port}"]  # fmt: skip
            if os.geteuid() == 0:
                abrmd.append("--allow-root")
            self._spawn(abrmd, env={"DBUS_SESSION_BUS_ADDRESS": self.bus_address})
            self.tcti = f"tabrmd:bus_name={bus_name},bus_type=session"
            self._await(lambda: self._tool(["tpm2_getcap", "properties-fixed"], check=False) == 0,
                       "the TPM, through tpm2-abrmd")  # fmt: skip
            self._tool(["tpm2_ptool", "init", "--path", str(self.store)])
            self._tool(["tpm2_ptool", "addtoken", "--pid=1", f"--label={label}", f"--userpin={self.pin}",
                       f"--sopin={so_pin}", "--path", str(self.store)])  # fmt: skip
        except BaseException:
            self.close()
            raise
        journal.append(
            "lifecycle", "token.created", channel=name,
            attributes={"label": label, "module": Path(self.module).name, "tpm": "swtpm"},
        )  # fmt: skip

    @property
    def env(self) -> dict[str, str]:
        """Environment variables that a process needs to find this token."""
        return {
            "TPM2_PKCS11_STORE": str(self.store),
            "TPM2_PKCS11_TCTI": self.tcti,
            "TPM2TOOLS_TCTI": self.tcti,
            "DBUS_SESSION_BUS_ADDRESS": self.bus_address,
        }

    def _generate_key(self, object_label: str, key_type: str, object_id: bytes | None) -> tuple[Any, bytes]:
        from cryptography.hazmat.primitives import serialization

        if key_type not in ("P-256", "P-384"):
            raise ValueError(f"key type {key_type!r}: the TPM token generates P-256 and P-384 keys")
        key_id = object_id if object_id is not None else secrets.token_bytes(20)
        request = {"module": self.module, "token": self.label, "pin_file": str(self.pin_file),
                   "label": object_label, "key_type": key_type, "id": key_id.hex()}  # fmt: skip
        result = subprocess.run(
            [sys.executable, __file__, "generate"], input=json.dumps(request),
            env={**os.environ, **self.env}, capture_output=True, text=True, timeout=HELPER_TIMEOUT,
        )  # fmt: skip
        if result.returncode != 0:
            raise HarnessError(f"token generate failed: {result.stderr.strip()[-2000:]}")
        found = json.loads(result.stdout)
        self.journal.append(
            "lifecycle", "token.key_generated", channel=self.name, direction="outbound",
            attributes={"label": object_label, "key_type": key_type, "id": key_id.hex(),
                        "public_key_sha256": found["public_key_sha256"]},
        )  # fmt: skip
        return serialization.load_der_public_key(bytes.fromhex(found["spki"])), key_id

    def close(self) -> None:
        for process in reversed(self._processes):
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
        self._processes.clear()

    def __enter__(self) -> TpmToken:
        return self

    def __exit__(self, *exc: object) -> None:
        self.close()

    def _spawn(self, command: list[str], env: dict[str, str] | None = None) -> None:
        log = open(self.workdir / f"{Path(command[0]).name}.log", "w")  # noqa: SIM115  kept by the process
        self._processes.append(subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
            env={**os.environ, **(env or {})},
        ))  # fmt: skip
        log.close()

    def _tool(self, command: list[str], *, check: bool = True) -> int:
        result = subprocess.run(
            command, env={**os.environ, **self.env}, capture_output=True, text=True, timeout=HELPER_TIMEOUT
        )
        if check and result.returncode != 0:
            raise HarnessError(f"{command[0]} {command[1]} failed: {result.stderr.strip()[-2000:]}")
        return result.returncode

    def _await(self, ready: Any, what: str) -> None:
        deadline = time.monotonic() + START_TIMEOUT
        while not ready():
            for process in self._processes:
                if process.poll() is not None:
                    raise HarnessError(f"{process.args[0]} exited ({process.returncode}) "
                                       f"before {what} was ready")  # fmt: skip
            if time.monotonic() > deadline:
                raise HarnessError(f"{what} not ready after {START_TIMEOUT:.0f} s")
            time.sleep(0.05)


def _generate(request: dict[str, Any]) -> dict[str, str]:
    """Generate the key pair in the token: sensitive, never extractable, and
    able to sign, with the decryption tpm2-pkcs11 insists on."""
    import hashlib

    import pkcs11
    from pkcs11 import Attribute, KeyType
    from pkcs11.util.ec import encode_ec_public_key, encode_named_curve_parameters

    token = pkcs11.lib(request["module"]).get_token(token_label=request["token"])
    pin = Path(request["pin_file"]).read_text().strip()
    curve = {"P-256": "secp256r1", "P-384": "secp384r1"}[request["key_type"]]
    key_id = bytes.fromhex(request["id"])
    with token.open(rw=True, user_pin=pin) as session:
        parameters = session.create_domain_parameters(
            KeyType.EC, {Attribute.EC_PARAMS: encode_named_curve_parameters(curve)}, local=True
        )
        public_key, _ = parameters.generate_keypair(
            store=True, label=request["label"], id=key_id,
            public_template={Attribute.TOKEN: True, Attribute.VERIFY: True, Attribute.ENCRYPT: True,
                             Attribute.WRAP: False},
            private_template={Attribute.TOKEN: True, Attribute.PRIVATE: True, Attribute.SENSITIVE: True,
                              Attribute.EXTRACTABLE: False, Attribute.SIGN: True, Attribute.DECRYPT: True,
                              Attribute.UNWRAP: False, Attribute.DERIVE: False},
        )  # fmt: skip
        spki = bytes(encode_ec_public_key(public_key))
    return {"spki": spki.hex(), "public_key_sha256": hashlib.sha256(spki).hexdigest()}


if __name__ == "__main__":
    if sys.argv[1:] != ["generate"]:
        raise SystemExit("usage: tpm_token.py generate < request.json")
    print(json.dumps(_generate(json.load(sys.stdin))))
