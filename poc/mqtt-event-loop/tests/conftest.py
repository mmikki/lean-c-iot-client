"""PoC-2 fixtures: Mosquitto with TLS, tiny-test-harness's MQTT proxy in
front of it, a cloud-side MQTT client, and the device (poc-mqtt).

    poc-mqtt --TCP--> MqttProxy --TLS--> Mosquitto <--TLS-- cloud (MqttClient)

The device speaks plain TCP to the proxy: PoC-2 is about MQTT in the event
loop, and TLS without blocking is the spike's. The proxy opens TLS to the
broker with a certificate whose common name is the device's client ID.
The broker keeps sessions in memory only, so restarting it loses them.
"""

from __future__ import annotations

import json
import ssl
import time
from pathlib import Path
from typing import Any, Callable

import pytest
import trustme

from tiny_test_harness import DutProcess
from tiny_test_harness.journal import ExpectationFailed
from tiny_test_harness.mqtt import Mosquitto, MqttClient
from tiny_test_harness.mqtt_proxy import MqttProxy

ROOT = Path(__file__).resolve().parents[1]
MEASUREMENTS = ROOT / "build" / "measurements.jsonl"
CLIENT_ID = "poc-mqtt"


def record_measurement(**values: object) -> None:
    MEASUREMENTS.parent.mkdir(exist_ok=True)
    with MEASUREMENTS.open("a") as out:
        out.write(json.dumps(values) + "\n")


def client_context(ca: trustme.CA, common_name: str) -> ssl.SSLContext:
    context = ssl.create_default_context(ssl.Purpose.SERVER_AUTH)
    ca.configure_trust(context)
    ca.issue_cert(f"{common_name}.test", common_name=common_name).configure_cert(context)
    return context


@pytest.fixture(scope="session")
def ca() -> trustme.CA:
    return trustme.CA()


@pytest.fixture
def broker(journal, tmp_path, ca):
    files = tmp_path / "broker"
    files.mkdir()
    server = ca.issue_cert("localhost")
    server.cert_chain_pems[0].write_to_path(files / "cert.pem")
    server.private_key_pem.write_to_path(files / "key.pem")
    ca.cert_pem.write_to_path(files / "ca.pem")
    with Mosquitto(journal, files, certfile=files / "cert.pem", keyfile=files / "key.pem",
                   cafile=files / "ca.pem", persistence=False) as broker:
        broker.start()
        yield broker


@pytest.fixture
def proxy(journal, broker, ca):
    with MqttProxy(journal, "localhost", broker.port, name="mqtt",
                   upstream_context=client_context(ca, CLIENT_ID)) as proxy:
        yield proxy


@pytest.fixture
def cloud(journal, broker, ca):
    with MqttClient(journal, "localhost", broker.port, subscribe=["poc/out"],
                    ssl_context=client_context(ca, "cloud")) as cloud:
        yield cloud


@pytest.fixture(params=["5", "3"], ids=["mqtt5", "mqtt3"])
def mqtt_version(request) -> str:
    """Which build: coreMQTT 5.0.2 (MQTT 5, the default) or 2.3.1 (3.1.1).
    A test for one version only parametrizes this name itself."""
    return request.param


@pytest.fixture
def device(journal, proxy, mqtt_version):
    """Start poc-mqtt against the proxy: device(publish_every=500, ...)."""
    binary = ROOT / "build" / f"mqtt{mqtt_version}" / "poc-mqtt"
    if not binary.exists():
        pytest.fail(f"{binary} is missing: run scripts/build.sh first")
    duts: list[DutProcess] = []

    def start(**options: Any) -> DutProcess:
        command = [str(binary), "--port", str(proxy.port), "--client-id", CLIENT_ID]
        for name, value in options.items():
            flag = "--" + name.replace("_", "-")
            command += [flag] if value is True else [flag, str(value)]
        dut = DutProcess(journal, command, name="device")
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
