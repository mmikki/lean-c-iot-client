"""Registration and the simple configuration model (REG-4 to REG-8, CFG-1
to CFG-6, CFG-8, MQTT-8; client-plan.md, section 8; api-design.md, section
25): iotc-ref-simple --register against the cloud handler, through Mosquitto with the test-broker's access rules, and the
domains kept across a restart with --state-dir."""

from __future__ import annotations

from conftest import COMMAND, REGISTER, REPLY, SERIAL, TELEMETRY, V311, logged, ping

ACK_TIMEOUT_MS = 1000

REGISTERING = ("--register", "--reg-ack-timeout", ACK_TIMEOUT_MS)
SLACK = 0.3  # seconds: the harness stamps what it receives, a little later than sent


def test_registers_then_takes_each_domain_and_acknowledges_it(device, link, handler, cloud):
    device.start(*REGISTERING)
    registration = handler.register()
    assert registration["serial"] == SERIAL
    assert registration["client"]["mqtt"] == ("3.1.1" if V311 else "5")
    assert registration["client"]["tls"] in ("1.2", "1.3")
    assert registration["app"] == {"version": "1.0.0"}
    assert registration["config"] == {"debug": "0", "mqtt": "0", "telemetry": "0"}
    device.wait_for_log("app.registered")

    # Assigned while connected, a domain arrives at once.
    handler.configure("telemetry", "12", {"enabled": True, "interval_s": 1})
    assert handler.config_ack("telemetry") == {"v": 1, "version": "12", "result": "applied"}
    device.wait_for_log("app.config", domain="telemetry", version="12", every_ms=1000)
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()
    handler.configure("debug", "7", {"level": {"default": "info", "reg": "debug"}})
    assert handler.config_ack("debug") == {"v": 1, "version": "7", "result": "applied"}
    handler.configure("mqtt", "3", {"keep_alive_s": 300})
    assert handler.config_ack("mqtt") == {"v": 1, "version": "3", "result": "applied_next_connection"}


def test_without_an_acknowledgement_it_resends_with_backoff_and_the_same_request_id(device, link, handler):
    device.start(*REGISTERING)
    requests = {handler.registration()["req"] for _ in range(3)}
    assert len(requests) == 1

    # Each wait is from half the limit to the limit, which doubles: 1 s, then 2 s.
    times = [device.wait_for_log("reg.sent", attempt=n).record.mono_time for n in (1, 2, 3)]
    limit = ACK_TIMEOUT_MS / 1000
    for gap in (times[1] - times[0], times[2] - times[1]):
        assert limit / 2 - SLACK <= gap <= limit + SLACK, f"{gap:.2f} s for a limit of {limit} s"
        limit *= 2


def test_an_acknowledgement_of_another_request_or_a_second_one_changes_nothing(device, link, handler):
    device.start(*REGISTERING)
    req = handler.registration()["req"]
    handler.ack("00000000" if req != "00000000" else "11111111")
    device.wait_for_log("reg.ignored", why="other_request")
    device.expect_no_log("app.registered", duration=0.3)

    handler.ack(req)
    device.wait_for_log("app.registered")
    handler.ack(req)  # the same word again
    device.wait_for_log("reg.ignored", why="repeated")
    device.expect_no_log("app.registered", duration=0.5)


def test_publishes_wait_for_the_acknowledgement_on_every_connection(device, link, handler, cloud, journal):
    # QoS 0: a QoS 1 message the client still holds would be sent again
    # on the new connection before the registration (see api-design.md,
    # section 15, 6d).
    # Telemetry is off until the cloud enables it (CFG-10), so on the first
    # connection a command meets the gate: dropped as it arrives (REG-15).
    device.start(*REGISTERING, "--qos", 0)
    first = handler.registration()
    device.wait_for_log("app.subscribed", filter=COMMAND)
    cloud.publish(COMMAND, ping(1), qos=1)
    device.wait_for_log("mqtt.gated", topic_len=len(COMMAND), qos=1)
    device.expect_no_log("app.command", duration=0.5)
    cloud.expect_no_publish(REPLY, duration=0.5)

    handler.ack(first["req"])
    device.wait_for_log("app.registered")
    handler.enable_telemetry(version="12")
    cloud.wait_for_publish(TELEMETRY)

    link.drop_connections()
    device.wait_for_log("app.unregistered")
    second = handler.registration()
    while second["req"] == first["req"]:  # a resend before the first acknowledgement
        second = handler.registration()
    assert second["config"]["telemetry"] == "12"  # what it has applied (CFG-4)
    mark = journal.last_seq
    # Still enabled (CFG-10: kept across reconnects), and gated again
    gated = logged(journal, "app.not_published", mark, timeout=3, topic=TELEMETRY, why="IOTC_E_GATED")
    assert gated.seq > mark

    handler.ack(second["req"])
    registered = logged(journal, "app.registered", mark)
    received = [r for r in journal.records(mark)
                if r.channel == "cloud" and r.direction == "inbound" and r.attributes.get("topic") == TELEMETRY and r.seq < registered.seq]  # fmt: skip
    assert not received, "telemetry reached the cloud before the new acknowledgement"
    cloud.wait_for_publish(TELEMETRY)


def test_a_domain_with_any_part_wrong_is_refused_whole(device, link, handler):
    device.start(*REGISTERING)
    handler.register()
    handler.enable_telemetry(interval_s=2, version="12")
    handler.configure("telemetry", "13", {"enabled": False, "interval_s": 0})
    assert handler.config_ack("telemetry") == {
        "v": 1, "version": "13", "result": "refused", "reason": "interval_s is 1 to 86400, enabled true or false"}  # fmt: skip
    device.wait_for_log("app.config", domain="telemetry", result=2, every_ms=2000)  # not disabled

    handler.configure("mqtt", "4", {"keep_alive_s": 300, "backoff": {"base_ms": 50}}, valid=False)
    assert handler.config_ack("mqtt") == {"v": 1, "version": "4", "result": "refused", "reason": "out of range"}
    handler.configure("debug", "8", {"level": {"default": "info", "tls": "debug"}}, valid=False)
    assert handler.config_ack("debug")["reason"] == "unknown log module"


# --- Capabilities off until the cloud enables them (CFG-10) --------------------------------


def test_telemetry_is_off_until_the_cloud_enables_it_and_off_again_without_enabled(device, link, handler, cloud):
    device.start(*REGISTERING)
    handler.register()
    device.wait_for_log("app.registered")
    cloud.expect_no_publish(TELEMETRY, duration=1.5)

    handler.enable_telemetry()
    cloud.wait_for_publish(TELEMETRY)

    # The domain is the whole of the settings: without "enabled", off.
    handler.configure("telemetry", "2", {"interval_s": 1})
    assert handler.config_ack("telemetry")["result"] == "applied"
    device.wait_for_log("app.config", domain="telemetry", version="2", every_ms=0)
    cloud.expect_no_publish(TELEMETRY, duration=1.5)


def test_enabled_without_an_interval_is_refused(device, link, handler, cloud):
    device.start(*REGISTERING)
    handler.register()
    handler.configure("telemetry", "1", {"enabled": True})
    assert handler.config_ack("telemetry") == {
        "v": 1, "version": "1", "result": "refused", "reason": "interval_s is needed when enabled"}  # fmt: skip
    cloud.expect_no_publish(TELEMETRY, duration=1.5)


def test_without_storage_a_restart_turns_telemetry_off_again(device, link, handler, cloud):
    device.start(*REGISTERING)
    handler.register()
    handler.enable_telemetry()
    cloud.wait_for_publish(TELEMETRY)
    assert device.stop().code == 0

    device.start(*REGISTERING)
    assert handler.register()["config"]["telemetry"] == "0"
    device.wait_for_log("app.registered")
    cloud.expect_no_publish(TELEMETRY, duration=1.5)


def test_publish_every_is_refused_with_registration(device, link):
    device.start(*REGISTERING, "--publish-every", 1000)
    device.wait_for_log("app.config_error")
    device.wait_for_exit(code=2)


def test_an_unknown_domain_is_refused(device, link, handler):
    device.start(*REGISTERING)
    handler.register()
    handler.configure("lights", "2", {"on": True})
    assert handler.config_ack("lights") == {"v": 1, "version": "2", "result": "refused", "reason": "unknown domain"}


def test_a_domain_too_large_to_receive_is_never_taken(device, link, handler):
    """CFG-9: the cloud must keep a domain within client.max_packet. With
    MQTT 5 the broker keeps to it itself, from the CONNECT's Maximum Packet
    Size, and drops the message; with 3.1.1 it sends it, and the client
    drops it and says so (MQTT-8)."""
    device.start(*REGISTERING)
    registration = handler.register()
    max_packet = registration["client"]["max_packet"]
    handler.configure("telemetry", "14", {"interval_s": 1, "note": "x" * max_packet})
    if V311:
        device.wait_for_log("mqtt.dropped")
    handler.cloud.expect_no_publish(f"d2c/{SERIAL}/config/telemetry/ack", duration=1)
    device.expect_no_log("conn.failed", duration=0.1)  # still connected, still registered

    handler.configure("telemetry", "15", {"interval_s": 1})
    assert handler.config_ack("telemetry")["result"] == "applied"


def test_refused_it_stays_connected_and_asks_again_until_stored(device, link, handler):
    """A refused registration only stops the device: it stays connected,
    its gate shut, and asks again with the same request; the cloud's later
    word lets it in (REG-6, REG-7, REG-14)."""
    device.start(*REGISTERING)
    req = handler.registration()["req"]
    handler.ack(req, "refused", "serial does not match the certificate")
    device.wait_for_log("app.registration_refused", reason="serial does not match the certificate")
    assert handler.registration()["req"] == req  # asked again, on the same connection
    handler.ack(req, "stored")
    device.wait_for_log("app.registered")
    device.expect_no_log("conn.failed", duration=0.1)


def test_held_it_asks_again_and_is_let_in_when_released(device, link, handler):
    """hold keeps the gate shut until the cloud releases the device with
    stored; a later hold shuts it again (REG-7, REG-13)."""
    device.start(*REGISTERING)
    req = handler.registration()["req"]
    handler.ack(req, "hold", "configuration differs")
    device.wait_for_log("reg.state", reg_state="held")
    device.wait_for_log("app.registration_held", reason="configuration differs")
    assert handler.registration()["req"] == req
    handler.ack(req, "stored")
    device.wait_for_log("app.registered")
    handler.ack(req, "hold")
    device.wait_for_log("reg.state", reg_state="held")
    assert handler.registration()["req"] == req  # asking again once held


def test_a_publish_to_another_devices_topic_is_refused(device, link, cloud):
    """The broker's access rules refuse it. MQTT 5's PUBACK says so, and the
    client reports the refusal (CONN-9); MQTT 3.1.1's has no reason code, so
    there the server drops it unseen."""
    other = "d2c/SN-9999/telemetry"
    device.start("--publish-every", 60000, "--qos", 1, "--telemetry-serial", "SN-9999")
    if not V311:
        device.wait_for_log("app.published", result=2, reason_code=0x87)
        device.wait_for_log("mqtt.refused", operation="publish", reason_code=0x87)
    cloud.expect_no_publish(other, duration=1)


# --- Configuration kept across a restart (CFG-6) ------------------------------------------


def test_the_domains_applied_are_kept_across_a_restart(device, link, mqtt_proxy, handler, tmp_path):
    """The cloud sends nothing after the restart: the device registers the
    versions it kept, and its first CONNECT has the kept keep-alive."""
    state = tmp_path / "state"
    state.mkdir()
    device.start(*REGISTERING, "--state-dir", state)
    assert handler.register()["config"] == {"debug": "0", "mqtt": "0", "telemetry": "0"}
    handler.configure("mqtt", "3", {"keep_alive_s": 300})
    assert handler.config_ack("mqtt")["result"] == "applied_next_connection"
    handler.configure("telemetry", "12", {"enabled": True, "interval_s": 2})
    assert handler.config_ack("telemetry")["result"] == "applied"
    handler.configure("debug", "7", {"level": {"default": "info"}})
    assert handler.config_ack("debug")["result"] == "applied"
    assert sorted(p.name for p in state.iterdir()) == ["mqtt.cfg", "telemetry.cfg"]  # debug isn't kept
    assert device.stop().code == 0

    device.start(*REGISTERING, "--state-dir", state)
    device.wait_for_log("cfg.restored", domain="mqtt", cfg_result="applied_next_connection")
    device.wait_for_log("app.config", domain="telemetry", version="12", every_ms=2000, restored=True)
    assert handler.register()["config"] == {"debug": "0", "mqtt": "3", "telemetry": "12"}
    mqtt_proxy.wait_for_packet("CONNECT", sender="client", where={"keep_alive": 300})


def test_a_domain_that_cant_be_kept_is_applied_all_the_same(device, link, handler, cloud, tmp_path):
    """CFG-6: without its state directory, as on a file system gone bad."""
    device.start(*REGISTERING, "--state-dir", tmp_path / "gone")
    handler.register()
    handler.configure("telemetry", "4", {"enabled": True, "interval_s": 1})

    assert handler.config_ack("telemetry") == {"v": 1, "version": "4", "result": "applied"}
    assert device.wait_for_log("cfg.store_failed", domain="telemetry", level="warn").get("error") != 0
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()


def test_a_damaged_record_is_erased_and_the_domain_sent_again_is_kept(device, link, handler, tmp_path):
    state = tmp_path / "state"
    state.mkdir()
    (state / "mqtt.cfg").write_bytes(b"IOTC\x01\x00\x00\x00 cut short")
    device.start(*REGISTERING, "--state-dir", state)

    device.wait_for_log("cfg.restored", domain="mqtt", cfg_result="refused", why="invalid")
    assert not (state / "mqtt.cfg").exists()
    assert handler.register()["config"]["mqtt"] == "0"
    handler.configure("mqtt", "3", {"keep_alive_s": 300})
    assert handler.config_ack("mqtt")["result"] == "applied_next_connection"
    assert (state / "mqtt.cfg").read_bytes()[:4] == b"IOTC"
