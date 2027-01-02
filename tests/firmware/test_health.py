"""The health report from the board (docs/health-report.md; api-design.md,
section 50): its work, its problem, and its Ethernet cable, which QEMU can
pull. The first report goes within a random minute after the device may
tell, so these tests wait up to that long. When reports go is the unit
tests' (tests/unit/test_health.c), on a clock of their own."""

from __future__ import annotations

import time

import pytest
from recon_bridge import Bridge
from system_conftest import SERIAL

HEALTH = f"d2c/{SERIAL}/health"
FIRST_S = 60 + 10


def report(cloud, handler) -> dict:
    message = cloud.wait_for_publish(HEALTH, FIRST_S)
    assert message.qos == 1
    return handler.check("health.schema.json", message.json())


@pytest.mark.needs("exit", "host-flash")
def test_a_board_tells_how_it_is_as_often_as_the_cloud_says(device, link, handler, cloud, tmp_path):
    """Its telemetry as its work, but not while it is held, the sensor that
    fails as its problem, and the least memory that was free. The cloud's
    interval is applied, and kept over a restart."""
    bridge = Bridge(cloud, SERIAL)
    settings = {"register": 1, "reg_ack_timeout": 30000, "flash_file": str(tmp_path / "flash.bin"), "health": 1}
    device.start(**settings)
    bridge.registered(handler, timeout=20)
    assert bridge.take("state", timeout=20)["domains"]["health"]["n"] == 0
    bridge.desire({"interval_s": 600}, domain="health")
    assert bridge.take("state")["domains"]["health"]["n"] == 1
    bridge.desire({"enabled": True, "interval_s": 1})
    bridge.take("state")
    assert device.stop(timeout=10).code == 0

    # Telemetry is due from the start now. The report may go before much work
    # was due: then from the start.
    for _ in range(4):
        device.start(**settings, io=1, io_fail_every=2)
        handler.ack(handler.registration(timeout=20)["req"])
        told = report(cloud, handler)
        if told.get("app", {"expected": 0})["expected"] >= 4:
            break
        assert device.stop(timeout=10).code == 0
    device.wait_for_log("health.sent")
    assert told["interval_s"] == 600
    assert 0 < told["app"]["done"] < told["app"]["expected"]
    assert [p["code"] for p in told["problems"]] == ["sensor_read"]
    assert (told["link"]["type"], told["link"]["downs"], told["link"]["down_s"]) == ("ethernet", 0, 0)
    assert told["link"]["segments"] > 0
    assert 0 < told["platform"]["free_memory_min"] < 65536   # of FreeRTOS's heap
    assert device.stop(timeout=10).code == 0

    # While the cloud holds the board, the client refuses its readings: no
    # work, neither done nor expected. Last, as a held board registers again.
    device.start(**settings, io=1, io_fail_every=2)
    registration = handler.registration(timeout=20)
    device.wait_for_log("app.not_published", why="IOTC_E_GATED")
    time.sleep(2.5)
    handler.ack(registration["req"], "hold", "a person looks at it")
    told = report(cloud, handler)
    assert "app" not in told, told["app"]
    assert [p["code"] for p in told["problems"]] == ["sensor_read"]


@pytest.mark.needs("host-flash", "cable")
@pytest.mark.parametrize("out_s, noticed", [(5, False), (22, True)], ids=["shorter", "longer"])
def test_a_pulled_cable_is_told(out_s, noticed, device, link, handler, cloud, lan, tmp_path):
    """For less time than the client needs to find it, and for more. An idle
    client finds it by its own ping, without TCP's keep-alive. Nothing is
    told before the registration's answer, so the cable is back by then."""
    device.start(register=1, reg_ack_timeout=120000, flash_file=str(tmp_path / "flash.bin"), health=1, keep_alive=10)
    registration = handler.registration(timeout=20)
    time.sleep(1.5)   # its cable has been seen in
    lan.cable(False)
    pulled = time.monotonic()
    if noticed:
        device.wait_for_log("conn.failed", reason="ping_timeout", timeout=out_s - 2)
    time.sleep(pulled + out_s - time.monotonic())
    lan.cable(True)
    if noticed:
        registration = handler.registration(timeout=30)
    handler.ack(registration["req"])

    told = report(cloud, handler)
    assert told["link"]["downs"] == 1
    assert out_s - 1 <= told["link"]["down_s"] <= out_s + 2   # it looks once a second
    if noticed:
        assert told["client"]["ended"]["ping_timeout"] == 1
        assert told["link"]["resent"] > 0   # the ping, until the client gave up
    else:
        assert told["client"]["ended"] == {}


@pytest.mark.needs("cable")
def test_an_idle_board_without_the_report_sends_nothing(device, link, broker, cloud, lan):
    """No report without its setting. And no packet between MQTT's pings, 300
    s apart: TCP's own keep-alive would send one within 23 s."""
    device.start()
    device.wait_connected()
    device.wait_for_log("app.subscribed", ok=True)
    time.sleep(3)
    before = len(lan.frames())
    cloud.expect_no_publish(HEALTH, duration=62)   # the first one would go within a minute
    assert before > 0
    # The network stack still asks for the gateway's address now and then (ARP).
    assert [f for f in lan.frames()[before:] if f[0] != "arp"] == []
