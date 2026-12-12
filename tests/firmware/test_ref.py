"""7d: the reference firmware (app/freertos) in QEMU as the device, against
the system tests' broker, cloud and MQTT proxy: what tests/system checks of
iotc-ref on Linux, here with the FreeRTOS PAL and the software token
(api-design.md, section 17)."""

from __future__ import annotations

import ssl

import pytest
from system_conftest import BACKOFF_BASE_MS, BACKOFF_MAX_MS, COMMAND, REGISTER, REPLY, SERIAL, TELEMETRY

# How long the device may take to notice that this host closed its
# connection. About 1 close in 100, QEMU's user network loses it, and the
# device finds out only by Plus-TCP's keep-alive, 20 s later
# (boards/mps2-an386/FreeRTOSIPConfig.h, ipconfigTCP_KEEP_ALIVE_INTERVAL).
CLOSE_NOTICED_S = 30


def test_connects_with_the_idevid_and_looks_the_broker_up(device, link, broker, cloud, dns):
    """Straight to Mosquitto, which checks the chain against the
    manufacturer's root alone: the device sends its IDevID CA too."""
    device.start(publish_every=200)

    assert link.wait_for_client_hello(timeout=20).server_name == "broker.test"
    assert link.wait_for_server_hello().attributes["version"] == "TLS 1.3"
    device.wait_for_log("identity.opened", key_bits=256, certs=2)
    device.wait_connected()
    assert {"host": "broker.test", "type": "A", "answered": True} in dns.queries()
    broker.wait_for_log(f"u'{SERIAL}'")  # the IDevID's common name as the user name
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}


@pytest.mark.parametrize("proxy_tls_max", [ssl.TLSVersion.TLSv1_2, ssl.TLSVersion.TLSv1_3],
                         ids=["tls1.2", "tls1.3"], indirect=True)  # fmt: skip
def test_presents_its_idevid_over_each_tls_version(device, link, mqtt_proxy, cloud, proxy_tls_max):
    device.start(publish_every=200)

    version = {ssl.TLSVersion.TLSv1_2: "TLS 1.2", ssl.TLSVersion.TLSv1_3: "TLS 1.3"}[proxy_tls_max]
    assert link.wait_for_server_hello(timeout=20).attributes["version"] == version
    device.wait_connected()
    handshakes = [r for r in mqtt_proxy.journal.records() if r.channel == "mqtt" and r.type == "tls.handshake"]
    peer = handshakes[0].attributes["peer_certificate"]
    assert peer["serial_number"] == SERIAL
    assert peer["hardware_module_name"] == {"hw_type": "2.999.1", "hw_serial": SERIAL}
    connect = mqtt_proxy.wait_for_packet("CONNECT", sender="client")
    assert connect.fields["client_id"] == SERIAL
    assert connect.fields["protocol_level"] == 5
    assert not connect.violations
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}


@pytest.mark.parametrize("broker_cert", ["untrusted"], indirect=True)
def test_refuses_a_server_it_doesnt_trust(device, link, broker):
    device.start()

    failed = device.wait_for_log("conn.failed", reason="tls_verify", timeout=20)
    assert failed.get("state") == "tls_handshake"
    device.wait_for_log("conn.failed", reason="tls_verify", timeout=20)  # and again, after the backoff
    device.expect_no_log("mqtt.connect_sent", duration=0.5)


@pytest.mark.parametrize("broker_trusts_device", [False], indirect=True)
def test_reports_a_server_that_doesnt_trust_it(device, link, broker):
    device.start()

    device.wait_for_log("conn.failed", reason="tls_alert", timeout=20)
    device.expect_no_log("mqtt.connack", duration=0.5)


def test_publishes_telemetry_and_answers_commands(device, link, broker, cloud):
    device.start(publish_every=200)
    device.wait_for_log("app.subscribed", ok=True, granted_qos=1, timeout=20)

    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 1}
    cloud.publish(COMMAND, {"do": "ping"}, qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "ping"}
    device.wait_for_log("app.command", topic=COMMAND, qos=1, dup=False)
    device.wait_for_log("app.published", result=1)


def test_a_publish_from_another_task_wakes_the_loop_at_once(device, link, broker, cloud):
    """The telemetry task publishes at QoS 0, so nothing comes back to wake
    the client's loop: with a keep-alive of 60 s, only pal_wake() sends each
    one at once."""
    device.start(publish_every=300, qos=0)
    device.wait_connected()

    times = [cloud.wait_for_publish(TELEMETRY).record.mono_time for _ in range(5)]
    gaps = [b - a for a, b in zip(times, times[1:])]
    assert all(0.1 < gap < 0.6 for gap in gaps), gaps


def test_reconnects_and_resends_what_wasnt_acknowledged(device, link, mqtt_proxy, cloud):
    rule = mqtt_proxy.intercept("PUBACK", sender="server")
    device.start(publish_every=60000)  # one message, at once

    lost = rule.wait(timeout=20)
    packet_id = lost.fields["packet_id"]
    lost.drop()
    mqtt_proxy.drop_connections()

    failed = device.wait_for_log("conn.failed", timeout=CLOSE_NOTICED_S)
    assert failed.get("delay_ms") <= BACKOFF_BASE_MS
    resent = mqtt_proxy.wait_for_packet("PUBLISH", sender="client", where={"packet_id": packet_id, "dup": True},
                                        timeout=20)  # fmt: skip
    assert resent.fields["topic"] == TELEMETRY
    device.wait_for_log("mqtt.session", session_present=True, resend=1)
    device.wait_for_log("app.published", result=1)
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}


def test_backs_off_while_the_broker_is_gone_and_reconnects(device, link, broker):
    device.start()
    device.wait_connected()

    # Attempts that failed before it connected count too: the delay starts
    # again from its base only after a stable connection (CONN-3).
    earlier = len(device.log_events("conn.failed"))
    broker.stop()  # its connection closes; then each try is refused at once
    delays = [device.wait_for_log("conn.failed", timeout=CLOSE_NOTICED_S if n == 0 else 10).get("delay_ms")
              for n in range(4)]  # fmt: skip
    for n, delay in enumerate(delays, start=earlier):  # full jitter, within base * 2^n and the maximum
        assert delay <= min(BACKOFF_BASE_MS << n, BACKOFF_MAX_MS), (earlier, delays)
    broker.start()
    device.wait_connected()


def test_registers_and_takes_the_telemetry_and_debug_domains(device, link, handler, cloud):
    device.start(register=1, reg_ack_timeout=2000)
    registration = handler.register(timeout=20)
    assert registration["serial"] == SERIAL
    assert registration["app"] == {"version": "1.0.0"}
    assert registration["config"] == {"debug": "0", "mqtt": "0", "telemetry": "0"}
    device.wait_for_log("app.registered")
    cloud.expect_no_publish(TELEMETRY, duration=1.5)  # off until the cloud enables it (CFG-10)

    handler.configure("telemetry", "12", {"enabled": True, "interval_s": 1})
    assert handler.config_ack("telemetry") == {"v": 1, "version": "12", "result": "applied"}
    device.wait_for_log("app.config", domain="telemetry", version="12", every_ms=1000)
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()
    handler.configure("debug", "7", {"level": {"default": "info", "reg": "debug"}})
    assert handler.config_ack("debug") == {"v": 1, "version": "7", "result": "applied"}
    cloud.expect_no_publish(REGISTER, duration=0.5)  # registered once


@pytest.mark.needs("exit")
def test_publish_every_is_refused_with_registration(device, link):
    """Telemetry is a capability: with registration, the cloud's telemetry
    domain enables it (CFG-10)."""
    device.start(register=1, publish_every=1000)
    device.wait_for_log("app.config_error", message="publish_every: not with register (CFG-10)")
    device.wait_for_exit(timeout=10, code=2)


@pytest.mark.needs("exit")
def test_stops_cleanly_with_disconnect(device, link, mqtt_proxy):
    device.start()
    device.wait_connected()

    assert device.stop(timeout=10).code == 0
    disconnect = mqtt_proxy.wait_for_packet("DISCONNECT", sender="client")
    assert not disconnect.violations
    device.wait_for_log("conn.closed", detail="disconnect")
    stopped = device.wait_for_log("app.stopped")
    assert stopped.get("connects") == 1
    assert stopped.get("state") == 0


@pytest.mark.needs("power")
def test_comes_back_after_power_loss(device, link, broker, cloud):
    """Power off mid-session, without a DISCONNECT. What was flashed stays,
    so at power on it boots afresh and connects again."""
    device.start(publish_every=200)
    device.wait_connected()
    cloud.wait_for_publish(TELEMETRY)

    device.power_off()
    device.power_on()
    device.wait_for_log("identity.opened", key_bits=256, certs=2, timeout=20)
    device.wait_connected()
    for _ in range(50):  # past what was published before: a fresh boot counts from 0
        if cloud.wait_for_publish(TELEMETRY, timeout=20).json() == {"seq": 0}:
            break
    else:
        pytest.fail("no telemetry from 0 after power on")
