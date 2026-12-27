"""The reference application's check that the cloud still answers
(app/ref_monitor.h; api-design.md, section 39): what it asks, what counts as
an answer, and what it leaves for iotc-monitor. What that does with it needs a
whole system: tests/linux_vm/test_monitor.py."""

from __future__ import annotations

import pytest
from conftest import SERIAL, V311, logged

from tiny_test_harness.mqtt_codec import Packet

CHECK, CHECK_ACK = f"d2c/{SERIAL}/check", f"c2d/{SERIAL}/check/ack"
REGISTERING = ("--register", "--reg-ack-timeout", 30000)


@pytest.fixture
def run(device, tmp_path):
    """The unit's folder in memory, and the place of the device's storage."""
    (tmp_path / "run").mkdir()
    (tmp_path / "state").mkdir()
    device.env = {**(device.env or {}), "RUNTIME_DIRECTORY": str(tmp_path / "run")}
    return tmp_path / "run"


def start(device, handler, tmp_path, *options) -> dict:
    device.start(*REGISTERING, "--state-dir", tmp_path / "state", *options)
    return handler.registration()


@pytest.mark.emqx
def test_only_the_answer_to_its_question_counts(run, device, link, handler, cloud, journal, tmp_path):
    (tmp_path / "count").write_text("2 777600\n")
    first = start(device, handler, tmp_path, "--monitor-check", 3, "--monitor-record", tmp_path / "count")
    assert first["app"]["monitor"] == {"restarts": 2, "silent_s": 777600}
    assert first["platform"]["boot"]["reason"] == "reset"
    assert not (run / "heard").exists()
    handler.ack(first["req"])
    device.wait_for_log("app.registered")
    heard = run / "heard"
    before = int(heard.read_text())

    check = cloud.wait_for_publish(CHECK, 5).json()
    assert list(check) == ["id"] and len(check["id"]) == 8
    mark = journal.last_seq
    for wrong in ({"id": "00000000"}, {}, {"id": 1}):
        cloud.publish(CHECK_ACK, wrong, qos=1)
        mark = logged(journal, "app.check_ignored", mark).seq
    assert int(heard.read_text()) == before
    again = cloud.wait_for_publish(CHECK, 5).json()  # soon, and another
    assert again != check
    cloud.publish(CHECK_ACK, again, qos=1)
    logged(journal, "app.check_answered", mark)
    assert int(heard.read_text()) > before
    cloud.publish(CHECK_ACK, again, qos=1)
    logged(journal, "app.check_ignored", mark)

    # Nothing more: it connects again, and the registration has no count now.
    device.wait_for_log("app.check_reconnect", timeout=10)
    assert "monitor" not in handler.registration()["app"]


def test_a_refused_connection_is_an_answer(run, device, link, mqtt_proxy, handler, tmp_path):
    connack = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start(*REGISTERING, "--state-dir", tmp_path / "state", "--monitor-check", 60)
    connack.wait().replace(Packet("CONNACK", {"session_present": False, "reason_code": 5 if V311 else 0x87}))
    device.wait_for_log("conn.failed", reason="connack_refused")
    device.wait_for_log("conn.state", state="backoff")   # logged once the application has had the event
    assert int((run / "heard").read_text()) > 0


def test_a_busy_server_is_no_answer(run, device, link, mqtt_proxy, handler, tmp_path):
    connack = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start(*REGISTERING, "--state-dir", tmp_path / "state", "--monitor-check", 60)
    connack.wait().replace(Packet("CONNACK", {"session_present": False, "reason_code": 3 if V311 else 0x89}))
    device.wait_for_log("conn.failed")
    device.wait_for_log("conn.state", state="backoff")   # as above
    assert not (run / "heard").exists()


def test_off_it_asks_nothing_and_says_so(run, device, link, handler, cloud, tmp_path):
    handler.ack(start(device, handler, tmp_path)["req"])
    device.wait_for_log("app.registered")
    assert (run / "heard").read_text() == "off\n"
    assert not [e for e in device.log_events("app.subscribed") if e.get("filter") == CHECK_ACK]


@pytest.mark.parametrize("options", [("--monitor-check", 0, *REGISTERING), ("--monitor-check", 60)])
def test_a_wrong_setting_is_refused(options, device, link):
    device.start(*options)
    device.wait_for_log("app.config_error")
    device.wait_for_exit(code=2)
