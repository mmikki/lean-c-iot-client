"""Configuration reconciliation (docs/config-reconciliation.md): iotc-ref
--register, whose telemetry domain is the reconciliation module's,
against the PoC's cloud (poc/config-reconciliation/cloud.py), through
the broker with the test-broker's access rules. The registration announces
the module and its limits; the domains travel in deterministic CBOR on
d2c/{serial}/cfg/<type> and c2d/{serial}/cfg/<type>, at QoS 0."""

from __future__ import annotations

import contextlib
import sys
import time

import pytest
from conftest import BROKER, COMMAND, MAINT, RECONCILING, REPLY, ROOT, SERIAL, TELEMETRY, V311, logged, ping, pong
from recon_bridge import Bridge, check, digest, flood
from recon_bridge import raw_change as change_for
from tiny_test_harness.journal import ExpectationFailed
from tiny_test_harness.mqtt_codec import Packet

sys.path.insert(0, str(ROOT / "poc/config-reconciliation"))
import dcbor  # noqa: E402  the PoC's deterministic CBOR
from cloud import FETCHING, OK, REJECTED, UNKNOWN_BASE  # noqa: E402
from recon import EMPTY, h  # noqa: E402

STATE = f"d2c/{SERIAL}/cfg/state"
RESEND_S = 10  # IOTC_RECON_RESEND_MS
IOTC_MQTT_FALLBACK_TRIES = 3
# --fallback-span-ms: IOTC_MQTT_FALLBACK_SPAN_MS, 30 minutes, shortened for
# the tests; longer than three quick refusals take, at REFUSED_MS (#8).
FALLBACK_SPAN_MS = 4000


def unanswered(cloud) -> dict:
    """The device's next report, lost before the cloud had it: no
    acknowledgement."""
    message = cloud.wait_for_publish(STATE)
    msg = dcbor.decode(message.payload)
    check("state", msg)
    return msg


def raw_change(cloud, fields: dict) -> None:
    change_for(cloud, SERIAL, fields)


@pytest.mark.emqx
def test_announces_its_limits_reports_its_domains_and_applies_a_change(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)  # a new device: the empty map
    announced = bridge.registered(handler)
    state = announced.pop("state")
    assert announced == {
        "model": "recon", "domains": 16, "domain_bytes": 512, "local_edits": True, "audit_events": 32,
        "max_packet": 1920,
    }  # fmt: skip

    report = bridge.take("state")
    assert report["full"] is True
    new = {"schema": 1, "n": 0, "e": 0, "content": h(EMPTY)}
    assert report["domains"] == {"debug": new, "mqtt": new, "telemetry": new}  # the client's own and the app's
    assert state == digest(report["domains"])  # what the cloud computes, to compare with what it intends
    device.wait_for_log("recon.state", recon_state="online")
    device.wait_for_log("recon.sent", msg="state", queued=True)
    assert bridge.record.status["telemetry"] == OK

    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("recon.received", msg="change")
    device.wait_for_log("recon.applied", domain="telemetry", schema=1)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    report = bridge.take("state")
    assert "full" not in report
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK and not bridge.record.pending
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()

    # From an hour to a second: not an hour from now.
    bridge.desire({"enabled": True, "interval_s": 3600})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=3600000)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    cloud.wait_for_publish(TELEMETRY, timeout=5)
    cloud.wait_for_publish(TELEMETRY, timeout=5)


def test_the_client_s_own_domains_set_its_log_levels_and_its_next_connection(
    device, link, mqtt_proxy, handler, cloud, tmp_path
):
    """debug and mqtt, the simple model's settings and limits in CBOR: the
    log levels now, the keep-alive from the next connection, both kept."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")

    bridge.desire({"keep_alive_s": 600}, domain="mqtt")
    device.wait_for_log("recon.applied", domain="mqtt", schema=1)
    assert bridge.take("state")["domains"]["mqtt"]["n"] == 1
    bridge.desire({"keep_alive_s": 29}, domain="mqtt")  # under the limit
    assert bridge.take("state")["rejected"] == 2  # the change's number
    device.wait_for_log("recon.refused", domain="mqtt", recon_why="app")

    bridge.desire({"level": {"recon": "warn"}}, domain="debug")
    device.wait_for_log("recon.applied", domain="debug", schema=1)  # logged before the new levels
    assert bridge.take("state")["domains"]["debug"]["n"] == 1
    bridge.desire({"enabled": True, "interval_s": 1})
    device.expect_no_log("recon.applied", duration=2)  # recon's info, off now
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    assert bridge.record.status["debug"] == OK
    assert bridge.record.status["mqtt"] == REJECTED  # its last desire; the device keeps 600
    assert device.stop().code == 0

    device.start(*RECONCILING, "--state-dir", tmp_path)
    mqtt_proxy.wait_for_packet("CONNECT", sender="client", where={"keep_alive": 600})


def test_a_content_invalid_for_the_device_is_rejected_and_not_applied(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)
    bridge.registered(handler)
    bridge.take("state")

    bridge.desire({"enabled": True})  # without its interval
    report = bridge.take("state")
    assert report["rejected"] == 1
    assert report["domains"]["telemetry"]["n"] == 0
    assert bridge.record.status["telemetry"] == REJECTED
    device.wait_for_log("recon.refused", domain="telemetry")
    device.expect_no_log("app.recon_applied", duration=0.5)


@pytest.mark.emqx
def test_a_restart_applies_what_storage_kept_and_numbers_its_reports_higher(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    first = bridge.take("state")["seq"]
    bridge.desire({"enabled": True, "interval_s": 2})
    bridge.take("state")
    assert device.stop().code == 0

    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=2000)  # before it connects
    bridge.registered(handler)
    report = bridge.take("state")
    assert report["full"] is True
    assert report["seq"] > first + 1  # a new block of numbers at each start
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK


def test_a_cloud_without_the_content_fetches_it(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 3})
    bridge.take("state")
    assert device.stop().code == 0

    # Another cloud, which has neither the content nor its record.
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    assert bridge.record.status["telemetry"] == FETCHING
    content = bridge.take("content")
    assert content["domain"] == "telemetry" and content["schema"] == 1
    assert dcbor.decode(content["content"]) == {"enabled": True, "interval_s": 3}
    assert bridge.record.status["telemetry"] == UNKNOWN_BASE  # the content, but not the change that gave it


# --- Registration's gate, with the reconciled model (REG-8, RCN-4, RCN-7) --------------------


def test_nothing_goes_before_the_registration_is_stored_on_every_connection(device, link, handler, cloud, tmp_path):
    """Neither the application's publishes nor the reconciliation's report
    go before the cloud has stored the registration, with the device's
    limits; after a reconnect, the same, then a full report again.
    QoS 0: a QoS 1 message the client still holds would be sent again on
    the new connection before the registration (api-design.md, 15, 6d)."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--qos", 0, "--state-dir", tmp_path)
    first = handler.registration()
    device.wait_for_log("app.subscribed", filter=COMMAND)
    cloud.publish(COMMAND, ping(1), qos=1)
    device.wait_for_log("mqtt.gated", topic_len=len(COMMAND), qos=1)  # dropped as it arrives (REG-15)
    device.expect_no_log("app.command", duration=0.1)
    cloud.expect_no_publish(STATE, duration=1.5)  # resent registrations, but no report

    handler.ack(first["req"])
    bridge.cloud.registered(SERIAL, first["config"])
    device.wait_for_log("app.registered")
    assert bridge.take("state")["full"] is True
    bridge.desire({"enabled": True, "interval_s": 1})
    bridge.take("state")
    cloud.wait_for_publish(TELEMETRY)

    link.drop_connections()
    device.wait_for_log("app.unregistered")
    second = handler.registration()
    while second["req"] == first["req"]:  # a resend before the first acknowledgement
        second = handler.registration()
    device.wait_for_log("app.not_published", topic=TELEMETRY, why="IOTC_E_GATED")  # still enabled, gated again
    cloud.expect_no_publish(STATE, duration=1.5)
    cloud.expect_no_publish(TELEMETRY, duration=0.1)

    handler.ack(second["req"])
    bridge.cloud.registered(SERIAL, second["config"])
    report = bridge.take("state")
    assert report["full"] is True  # each connection's first report is whole
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK
    cloud.wait_for_publish(TELEMETRY)


@pytest.mark.emqx
def test_a_held_device_is_put_right_then_released(device, link, handler, cloud, tmp_path):
    """The cloud holds a device whose state isn't what it intends (REG-13):
    the device reports in full and takes the change with its gate shut, asks
    again with the new state's digest, and is released with stored."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    registration = handler.registration()
    bridge.cloud.registered(SERIAL, registration["config"])
    handler.ack(registration["req"], "hold", "configuration differs")
    device.wait_for_log("app.registration_held", reason="configuration differs")

    report = bridge.take("state")  # reconciled while held
    assert report["full"] is True
    domains = report["domains"]
    assert registration["config"]["state"] == digest(domains)
    bridge.desire({"enabled": True, "interval_s": 1})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    domains.update(bridge.take("state")["domains"])
    device.wait_for_log("app.not_published", topic=TELEMETRY, why="IOTC_E_GATED")  # enabled, but held
    cloud.expect_no_publish(TELEMETRY, duration=0.1)

    again = handler.registration()
    while again["config"]["state"] != digest(domains):  # resends from before the change
        assert again["req"] == registration["req"]
        again = handler.registration()
    handler.ack(again["req"])  # the state is what the cloud intends: released
    device.wait_for_log("app.registered")
    cloud.wait_for_publish(TELEMETRY)


# --- Nothing reaches the application before stored (REG-15) --------------------------------


def away(link, device, broker) -> None:
    """The device's connection lost, and no other let through until
    link.accept_connections(): its session stays with the broker. The
    broker has noticed it too: EMQX delivers a message it sent into the lost
    connection again, even once its Message Expiry has run out."""
    link.refuse_connections()
    link.drop_connections()
    device.wait_for_log("app.unregistered")
    if BROKER == "emqx":
        broker.wait_until_away(SERIAL)
    else:
        broker.wait_for_log(f"Client {SERIAL} closed its connection")


@pytest.mark.emqx
def test_a_command_queued_while_away_is_dropped_before_stored(device, link, broker, handler, cloud, journal, tmp_path):
    """A command the broker queued for the device's kept session, while the
    device was away, arrives right after CONNACK, before the registration:
    dropped, and so is one sent while held. One sent after stored is
    answered."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    away(link, device, broker)

    cloud.publish(COMMAND, ping("stale"), qos=1)  # queued: the session outlives the connection
    mark = journal.last_seq
    link.accept_connections()
    session = logged(journal, "mqtt.session", mark, timeout=10)
    assert session.attributes.get("session_present") is True
    logged(journal, "mqtt.gated", mark, topic_len=len(COMMAND), qos=1)
    registration = handler.registration()
    bridge.cloud.registered(SERIAL, registration["config"])

    handler.ack(registration["req"], "hold", "checking")
    device.wait_for_log("app.registration_held", reason="checking")
    mark = journal.last_seq
    cloud.publish(COMMAND, ping("while-held"), qos=1)
    logged(journal, "mqtt.gated", mark, topic_len=len(COMMAND), qos=1)

    handler.ack(registration["req"])  # released
    device.wait_for_log("app.registered")
    cloud.publish(COMMAND, ping("now"), qos=1)
    pong(cloud.wait_for_publish(REPLY), "now")
    device.wait_for_log("app.command", command="ping")   # the reply can come before the log line
    assert len(device.log_events("app.command")) == 1


@pytest.mark.emqx
def test_maintenance_reaches_a_held_device_and_not_a_refused_one(device, link, handler, cloud, journal, tmp_path):
    """A device held for its software (REG-15): its application's
    maintenance subscription passes the hold, and nothing else does;
    refused, not even maintenance."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    registration = handler.registration()
    bridge.cloud.registered(SERIAL, registration["config"])
    device.wait_for_log("app.subscribed", filter=MAINT, ok=True)

    handler.ack(registration["req"], "hold", "software 1.2.0 withdrawn")
    device.wait_for_log("app.registration_held")
    mark = journal.last_seq
    cloud.publish(MAINT, {"op": "update", "version": "1.2.1"}, qos=1)
    logged(journal, "app.maintenance", mark, topic=MAINT)
    cloud.publish(COMMAND, ping(2), qos=1)
    logged(journal, "mqtt.gated", mark, topic_len=len(COMMAND))

    handler.ack(registration["req"], "refused", "not served")
    device.wait_for_log("app.registration_refused", reason="not served")
    mark = journal.last_seq
    cloud.publish(MAINT, {"op": "restart"}, qos=1)
    logged(journal, "mqtt.gated", mark, topic_len=len(MAINT))
    assert len(device.log_events("app.maintenance")) == 1


@pytest.mark.emqx
@pytest.mark.skipif(V311, reason="MQTT 5's Message Expiry")
def test_an_expired_command_never_arrives(device, link, broker, handler, cloud, journal, tmp_path):
    """The cloud guide's expiry (section 7): the broker discards a queued
    command whose Message Expiry ran out, so the device never sees it;
    one without is queued and dropped before stored, as above."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    device.wait_for_log("app.registered")  # the device's log is read in order
    away(link, device, broker)

    cloud.publish(COMMAND, ping("expired"), qos=1, message_expiry=1)
    cloud.publish(COMMAND, ping("kept"), qos=1)
    time.sleep(2)  # past the first one's expiry, while it is queued
    mark = journal.last_seq
    link.accept_connections()
    logged(journal, "mqtt.gated", mark, timeout=10, topic_len=len(COMMAND))
    registration = handler.registration()  # the queue was delivered before it
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    device.expect_no_log("app.command", duration=0.5)
    gated = journal.records(mark)
    assert len([r for r in gated if r.channel == "device" and r.attributes.get("event") == "mqtt.gated"]) == 1


# --- Lost messages: QoS 0, acknowledged by the application (RCN-7, RCN-10) -------------------


def test_a_report_the_cloud_doesnt_acknowledge_is_sent_again_until_it_does(device, link, handler, cloud, tmp_path):
    """The full report, and later a domain's, each lost on the way back:
    sent again after IOTC_RECON_RESEND_MS, with a new number and what the
    domains have then, and no more once acknowledged."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    lost = unanswered(cloud)
    assert lost["full"] is True
    again = bridge.take("state", timeout=RESEND_S + 5)
    assert again["full"] is True and again["seq"] > lost["seq"]
    assert again["domains"] == lost["domains"]

    bridge.desire({"enabled": True, "interval_s": 1})
    lost = unanswered(cloud)
    assert lost["domains"]["telemetry"]["n"] == 1
    again = bridge.take("state", timeout=RESEND_S + 5)
    assert "full" not in again and again["seq"] > lost["seq"]
    assert again["domains"]["telemetry"] == lost["domains"]["telemetry"]
    assert bridge.record.status["telemetry"] == OK and not bridge.record.pending

    cloud.expect_no_publish(STATE, duration=RESEND_S + 1)  # acknowledged: no more


def test_a_change_sent_again_is_answered_again_and_applied_once(device, link, handler, cloud, tmp_path):
    """The cloud resends a change whose answer it lost: the device has
    applied it, so it answers with its state and applies nothing."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    lost = unanswered(cloud)  # the answer lost
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)

    assert bridge.cloud.resend(SERIAL)  # the cloud's timer: the same change
    bridge.send()
    report = bridge.take("state")
    assert report["domains"]["telemetry"] == lost["domains"]["telemetry"]
    assert bridge.record.status["telemetry"] == OK and not bridge.record.pending
    device.expect_no_log("app.recon_applied", duration=1)  # once only


# --- Changes the device doesn't take (RCN-8, RCN-17) -----------------------------------------


def test_a_change_made_for_another_state_or_schema_is_answered_with_the_state(device, link, handler, cloud,
                                                                              tmp_path):  # fmt: skip
    """The device never decides between two versions (design, 2.5): a
    change that expects a state it isn't in, or another schema, is not
    applied, and its answer is the domain's state, not a rejection."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    have = bridge.take("state")["domains"]["telemetry"]
    assert have["n"] == 1
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)

    for wrong in ({"schema": 1, "expect": [0, 0]}, {"schema": 2, "expect": [1, 0]}):
        raw_change(cloud, {"domain": "telemetry", "n": 2, "content": dcbor.encode({"enabled": False}), **wrong})
        report = bridge.take("state")
        assert report["domains"]["telemetry"] == have, wrong
        assert "rejected" not in report, wrong
    device.expect_no_log("app.recon_applied", duration=1)
    device.expect_no_log("recon.applied", duration=0.1)
    cloud.wait_for_publish(TELEMETRY)  # still the cloud's settings


def test_a_change_for_a_domain_the_device_doesnt_have_is_ignored(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")

    raw_change(cloud, {"domain": "lights", "schema": 1, "n": 1, "expect": [0, 0], "content": dcbor.encode({})})
    cloud.expect_no_publish(STATE, duration=1.5)  # nothing to report of a domain it hasn't
    device.expect_no_log("conn.failed", duration=0.1)

    bridge.desire({"enabled": True, "interval_s": 1})  # and the device goes on
    assert bridge.take("state")["domains"]["telemetry"]["n"] == 1
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)


def test_a_content_larger_than_the_device_announced_is_never_applied(device, link, handler, cloud, tmp_path):
    """RCN-17: a content over domain_bytes is rejected; a change over the
    client's max_packet doesn't reach the module at all, and the device
    stays connected. The PoC's cloud refuses to make either."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    limits = bridge.registered(handler)
    bridge.take("state")
    with pytest.raises(ValueError):
        bridge.desire({"enabled": True, "interval_s": 1, "note": "x" * limits["domain_bytes"]})

    over = dcbor.encode({"interval_s": 1, "note": "x" * limits["domain_bytes"]})
    assert limits["domain_bytes"] < len(over) < limits["max_packet"] - 100
    raw_change(cloud, {"domain": "telemetry", "schema": 1, "n": 1, "expect": [0, 0], "content": over})
    report = bridge.take("state")
    assert report["rejected"] == 1
    assert report["domains"]["telemetry"]["n"] == 0
    device.wait_for_log("recon.refused", domain="telemetry", recon_why="too_large", bytes=len(over))
    device.expect_no_log("app.recon_applied", duration=0.5)

    huge = dcbor.encode({"interval_s": 1, "note": "x" * limits["max_packet"]})
    raw_change(cloud, {"domain": "telemetry", "schema": 1, "n": 1, "expect": [0, 0], "content": huge})
    if V311:
        device.wait_for_log("mqtt.dropped")
    cloud.expect_no_publish(STATE, duration=1.5)
    device.expect_no_log("conn.failed", duration=0.1)  # still connected, still registered

    bridge.desire({"enabled": True, "interval_s": 1})
    assert bridge.take("state")["domains"]["telemetry"]["n"] == 1
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)


# --- The mqtt domain falls back (RCN-22) ----------------------------------------------------


@pytest.mark.emqx
def test_mqtt_content_the_broker_refuses_is_taken_back(device, link, mqtt_proxy, handler, cloud, tmp_path):
    """A keep-alive the broker won't take: each CONNECT with it refused, as
    an MQTT 3.1.1 broker with a lower maximum does (Mosquitto's
    max_keepalive), played by the proxy so that either build and either
    broker sees it. After IOTC_MQTT_FALLBACK_TRIES refusals spread over the
    fallback span, and not before (#8), the device goes back to the content
    that worked and reports the change as taken back; the cloud holds the
    domain and doesn't send it again."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path, "--fallback-span-ms", FALLBACK_SPAN_MS)
    bridge.registered(handler)
    bridge.take("state")

    bridge.desire({"keep_alive_s": 600}, domain="mqtt")
    device.wait_for_log("recon.applied", domain="mqtt", schema=1)
    assert bridge.take("state")["domains"]["mqtt"]["n"] == 1  # on trial: this connection was answered before

    connects = mqtt_proxy.intercept("CONNECT", sender="client", count=50)
    mqtt_proxy.drop_connections()  # lost after its answer: not counted
    refused = []
    while True:  # each CONNECT with the content on trial refused, until one comes without it
        caught = connects.wait(timeout=20)
        if caught.fields["keep_alive"] != 600:
            connects.cancel()
            caught.forward()
            break
        caught.answer(Packet("CONNACK", {"session_present": False, "reason_code": 2 if V311 else 0x83}))
        refused.append(time.monotonic())
        assert len(refused) < 20, "never taken back"
    fallback = device.wait_for_log("recon.fallback", domain="mqtt", fallback="before", rejected=1,
                                   failures=IOTC_MQTT_FALLBACK_TRIES, reason="connack_refused")  # fmt: skip
    assert len(refused) > IOTC_MQTT_FALLBACK_TRIES  # three quick refusals weren't enough
    assert refused[-1] - refused[0] >= FALLBACK_SPAN_MS / 1000 - 0.5  # the proxy's clock, not the device's
    assert fallback.fields["ms"] >= FALLBACK_SPAN_MS

    registration = handler.registration(timeout=20)  # the built-in keep-alive: answered
    bridge.cloud.registered(SERIAL, registration["config"])
    handler.ack(registration["req"])
    report = bridge.take("state")
    assert report["full"] is True
    assert report["domains"]["mqtt"] == {"schema": 1, "n": 0, "e": 0, "content": h(EMPTY), "rejected": 1}
    assert registration["config"]["state"] == digest(report["domains"])
    assert bridge.record.status["mqtt"] == REJECTED  # held for the agent: never sent again by itself
    assert not bridge.cloud.out
    assert [p.fields["keep_alive"] for p in mqtt_proxy.packets("CONNECT", sender="client")][-1] == 300


def test_a_broker_with_a_lower_keep_alive_maximum(device, link, broker, handler, cloud, tmp_path):
    """Mosquitto's own max_keepalive, below the content's (so not marked
    emqx: the test sets it in Mosquitto's configuration): it refuses an
    MQTT 3.1.1 CONNECT with more, so that build falls back; with MQTT 5 it
    answers with its Server Keep Alive instead, the connection is answered,
    and the content passes."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path, "--fallback-span-ms", FALLBACK_SPAN_MS)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"keep_alive_s": 600}, domain="mqtt")
    device.wait_for_log("recon.applied", domain="mqtt", schema=1)
    assert bridge.take("state")["domains"]["mqtt"]["n"] == 1

    with open(broker.config_file, "a") as conf:
        conf.write("max_keepalive 400\n")  # the built-in 300 s is within it
    broker.restart()  # the connection lost after its answer: not counted
    # Mosquitto 2.0.21 may end an MQTT 5 connection with a keep-alive over
    # its maximum at once ("exceeded timeout"), before its registration is
    # answered: answer each connection's until one reports. Those the device
    # sent meanwhile are passed over: it takes an answer only to its latest.
    for _ in range(IOTC_MQTT_FALLBACK_TRIES + 2):
        registration = handler.registration(timeout=30)
        bridge.cloud.registered(SERIAL, registration["config"])
        handler.ack(registration["req"])
        try:
            report = bridge.take("state", timeout=3)
            break
        except ExpectationFailed:
            with contextlib.suppress(ExpectationFailed):
                while True:
                    handler.registration(timeout=0.05)
    else:
        pytest.fail("no connection was answered")
    if V311:
        assert len(device.log_events("conn.failed")) >= 3
        device.wait_for_log("recon.fallback", domain="mqtt", fallback="before", rejected=1)
        assert report["domains"]["mqtt"]["rejected"] == 1
        assert bridge.record.status["mqtt"] == REJECTED
    else:
        assert report["domains"]["mqtt"]["n"] == 1 and "rejected" not in report["domains"]["mqtt"]
        device.expect_no_log("recon.fallback", duration=0.5)
        assert bridge.record.status["mqtt"] == OK


# --- The cloud is authoritative (RCN-21) -----------------------------------------------------


def test_the_empty_content_turns_telemetry_off_again(device, link, handler, cloud, tmp_path):
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    cloud.expect_no_publish(TELEMETRY, duration=1.5)  # off until the cloud enables it

    bridge.desire({"enabled": True, "interval_s": 1})
    bridge.take("state")
    cloud.wait_for_publish(TELEMETRY)

    bridge.desire({})  # the domain without configuration (design, 2.4)
    report = bridge.take("state")
    assert report["domains"]["telemetry"]["n"] == 2
    assert report["domains"]["telemetry"]["content"] == h(EMPTY)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)
    cloud.expect_no_publish(TELEMETRY, duration=2.5)


def test_registration_without_a_state_directory_is_refused_at_start(device, link):
    """RCN-14: the reconciled domains are kept, or the cloud's view of the
    device would be wrong after every restart."""
    device.start("--register")
    device.wait_for_log("app.config_error")
    device.wait_for_exit(code=2)


# --- Storage lost or damaged (RCN-14) --------------------------------------------------------


def flip_last_bit(data: bytes) -> bytes:
    """The content's last byte, interval_s 1 read as 3: still valid CBOR,
    which only the record's CRC tells from what was stored."""
    return data[:-1] + bytes([data[-1] ^ 0x02])


@pytest.mark.parametrize("damage", [lambda data: data[:7], flip_last_bit], ids=["cut_short", "bit_flipped"])
def test_a_damaged_domain_record_starts_the_domain_empty_and_the_cloud_sends_it_again(device, link, handler,
                                                                                       cloud, tmp_path, damage):  # fmt: skip
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    bridge.take("state")
    assert device.stop().code == 0

    records = [p for p in tmp_path.glob("recon_d*.cfg") if b"telemetry" in p.read_bytes()]
    assert len(records) == 1
    records[0].write_bytes(damage(records[0].read_bytes()))
    device.start(*RECONCILING, "--state-dir", tmp_path)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)  # empty: off
    device.wait_for_log("recon.started", damaged=1, level="warn")
    bridge.registered(handler)
    report = bridge.take("state")
    assert report["domains"]["telemetry"]["n"] == 0
    assert report["domains"]["telemetry"]["content"] == h(EMPTY)
    assert bridge.take("state")["domains"]["telemetry"]["n"] == 2  # the cloud's settings again
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    assert bridge.record.status["telemetry"] == OK


def test_a_device_whose_storage_was_wiped_gets_the_clouds_configuration_again(device, link, handler, cloud,
                                                                               tmp_path):  # fmt: skip
    """A factory reset, or a new storage: the device is as the factory
    left it (design, 2.1), and the cloud, which remembers it, brings it
    back to what it wants."""
    bridge = Bridge(cloud, SERIAL)
    first, wiped = tmp_path / "first", tmp_path / "wiped"
    first.mkdir()
    wiped.mkdir()
    device.start(*RECONCILING, "--state-dir", first)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    bridge.take("state")
    assert device.stop().code == 0

    device.start(*RECONCILING, "--state-dir", wiped)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)
    bridge.registered(handler)
    report = bridge.take("state")
    assert report["domains"]["telemetry"]["n"] == 0
    bridge.take("state")
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    assert bridge.record.status["telemetry"] == OK


def test_a_storage_that_takes_no_writes_leaves_the_device_reachable_until_it_does(device, link, handler, cloud,
                                                                                  tmp_path):  # fmt: skip
    """A full or failing storage at a start: the device connects, with the
    configuration storage has, registers and takes maintenance. It reports
    nothing under a number it can't keep, and takes no change, until
    storage works again; then it goes on by itself."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    seq = bridge.take("state")["seq"]
    bridge.desire({"enabled": True, "interval_s": 1})
    bridge.take("state")
    assert device.stop().code == 0

    blocked = tmp_path / "recon_c.tmp"  # where the store writes the counters first: a directory, so it can't
    blocked.mkdir()
    device.start(*RECONCILING, "--state-dir", tmp_path, "--storage-retry-ms", 2000)
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000)
    device.wait_for_log("recon.failed", recon_why="storage", level="error")
    bridge.registered(handler)
    cloud.publish(MAINT, "{}", qos=1)
    device.wait_for_log("app.maintenance")
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()
    raw_change(cloud, {"domain": "telemetry", "schema": 1, "n": 2, "expect": [1, 0], "content": EMPTY})
    device.wait_for_log("recon.ignored", recon_why="not_online")
    device.wait_for_log("recon.failed", recon_why="storage")  # tried again
    device.expect_no_log("recon.sent", duration=1)

    blocked.rmdir()
    device.wait_for_log("recon.started", damaged=0, timeout=20)
    report = bridge.take("state")
    assert report["full"] is True and report["seq"] > seq
    assert report["domains"]["telemetry"]["n"] == 1
    assert bridge.record.status["telemetry"] == OK
    bridge.desire({"enabled": True, "interval_s": 2})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=2000)
    assert bridge.take("state")["domains"]["telemetry"]["n"] == 2


# --- How often (CMD-4; api-design.md, section 62) --------------------------------------------


def on(n: int, before: int, interval_s: int) -> dict:
    return {"domain": "telemetry", "schema": 1, "n": n, "expect": [before, 0],
            "content": dcbor.encode({"enabled": True, "interval_s": interval_s})}  # fmt: skip


def test_a_flood_of_changes_gets_20_and_never_the_way_to_off(device, link, handler, cloud, tmp_path):
    """At the product's own numbers. The device stays reachable, another
    domain isn't delayed, and what the flood switched on can be switched off
    at once; on again waits for its turn."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    flood(cloud, SERIAL, 60)
    for n in range(1, 21):
        device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=(100 + n) * 1000)
    device.wait_for_log("recon.ignored", recon_why="too_often", domain="telemetry", level="warn")
    device.expect_no_log("recon.applied", duration=1)

    raw_change(cloud, {"domain": "debug", "schema": 1, "n": 1, "expect": [0, 0],
                       "content": dcbor.encode({"level": {"recon": "warn"}})})  # fmt: skip
    device.wait_for_log("recon.applied", domain="debug")
    raw_change(cloud, {"domain": "telemetry", "schema": 1, "n": 61, "expect": [20, 0], "content": EMPTY})
    device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=0)
    raw_change(cloud, on(62, 61, 1))
    device.expect_no_log("recon.applied", duration=1)
    device.expect_no_log("recon.ignored", duration=0.1)   # said once a minute
    cloud.publish(COMMAND, ping(1), qos=1)
    assert cloud.wait_for_publish(REPLY).json()["id"] == 1


def test_a_change_after_a_flood_arrives_by_itself(device, link, handler, cloud, tmp_path):
    """The operator's change waits, sent again as any without an answer, and
    nobody has to go to the device or start it again."""
    every_s = 4
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path, "--change-every-ms", every_s * 1000)
    bridge.registered(handler)
    bridge.take("state")
    flood(cloud, SERIAL, 40)
    device.wait_for_log("recon.ignored", recon_why="too_often", domain="telemetry")
    started = time.monotonic()
    applied = None
    while applied is None:
        assert time.monotonic() < started + every_s + 5, "not taken after its wait"
        raw_change(cloud, on(41, 20, 1))
        with contextlib.suppress(ExpectationFailed):
            applied = device.wait_for_log("app.recon_applied", domain="telemetry", every_ms=1000, timeout=0.5)
    assert "seq" in cloud.wait_for_publish(TELEMETRY).json()
    n = 0
    while n != 41:   # the flood's own answers first; with them used up, the next takes 30 s
        n = dcbor.decode(cloud.wait_for_publish(STATE, timeout=35).payload)["domains"].get("telemetry", {}).get("n")


def test_fetches_without_end_dont_crowd_out_the_telemetry(device, link, handler, cloud, tmp_path):
    """20 answers at once, then one each 30 s: none is lost, as what is owed
    still goes, and the telemetry goes on."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path)
    bridge.registered(handler)
    bridge.take("state")
    bridge.desire({"enabled": True, "interval_s": 1})
    have = bridge.take("state")["domains"]["telemetry"]["content"]
    fetch = {"v": 1, "domain": "telemetry", "hash": have}
    check("fetch", fetch)
    answers, content = 0, f"d2c/{SERIAL}/cfg/content"
    asked = time.monotonic()
    for _ in range(40):   # one at a time: a device answers those that come together once
        cloud.publish(f"c2d/{SERIAL}/cfg/fetch", dcbor.encode(fetch), qos=0)
        with contextlib.suppress(ExpectationFailed):
            cloud.wait_for_publish(content, timeout=0.2)
            answers += 1
    assert answers == 18, "20, with the two states before"
    assert time.monotonic() < asked + 20
    for _ in range(3):
        cloud.wait_for_publish(TELEMETRY, timeout=3)
    late = cloud.wait_for_publish(content, timeout=35)   # what is still owed
    assert dcbor.decode(dcbor.decode(late.payload)["content"]) == {"enabled": True, "interval_s": 1}
