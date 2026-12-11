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
broker = _system.broker
link = _system.link
SERIAL = _system.SERIAL
