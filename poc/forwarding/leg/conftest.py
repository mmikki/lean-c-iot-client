"""The system tests' fixtures (tests/system/conftest.py), for the
prototype: the token with the IDevID, the cloud broker with its access
rules, and the TCP proxy before it."""

from __future__ import annotations

import importlib.util
import sys
from pathlib import Path

SYSTEM = Path(__file__).parents[3] / "tests" / "system"
sys.path.insert(0, str(SYSTEM))
sys.path.insert(0, str(Path(__file__).parents[1]))       # stall_check's Broker
_spec = importlib.util.spec_from_file_location("system_conftest", SYSTEM / "conftest.py")
_system = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_system)

manufacturer = _system.manufacturer
server_ca = _system.server_ca
other_ca = _system.other_ca
token = _system.token
broker_cert = _system.broker_cert
broker_trusts_device = _system.broker_trusts_device


@_system.pytest.fixture
def broker(journal, tmp_path, manufacturer, server_ca, broker_cert, broker_trusts_device):
    """The system tests' cloud broker, with no queue limit: the recorder
    is a Python client, and the default of 1000 queued messages dropped
    QoS 1 in the burst after a held cloud, as in compare_check.py."""
    workdir = tmp_path / "broker"
    workdir.mkdir()
    broker_cert.cert_chain_pems[0].write_to_path(workdir / "cert.pem")
    broker_cert.private_key_pem.write_to_path(workdir / "key.pem")
    trusted = server_ca.cert_pem.bytes() + (manufacturer.root.cert_pem if broker_trusts_device else b"")
    (workdir / "clients-ca.pem").write_bytes(trusted)
    with _system.Mosquitto(journal, workdir, certfile=workdir / "cert.pem", keyfile=workdir / "key.pem",
                           cafile=workdir / "clients-ca.pem", acl=_system.ACL) as b:  # fmt: skip
        with open(b.config_file, "a") as f:
            f.write("max_queued_messages 0\n")
        b.start()
        yield b
link = _system.link
SERIAL = _system.SERIAL
