"""A hostile or broken MQTT server (docs/test-strategy.md, section 6): the
MQTT proxy sends the device what a server mustn't, in a live session, and
the device either keeps the connection or closes it and backs off.

Each case says which (its outcome):
- kept: the connection stays, and nothing malformed reaches the
  application;
- closed: the device ends the connection as a protocol error
  (`conn.failed`, reason `lost`), backs off and connects again;
- stalled: a packet that never ends holds the reading, until the
  keep-alive ends the connection (`ping_timeout`).

Every case then checks the same: the device answers a ping, and stops
cleanly, with exit code 0. The proxy plays the hostile server, so the broker
behind it makes no difference, and none is marked emqx. On the sanitizer build (scripts/check.sh
sanitizers) the leak sanitizer looks at that exit, and a report about the
device fails the case (conftest.py, `sanitizers`).

The packets are built with the harness's codec, which encodes any flags,
lengths and bodies (harness MQTT-10); bytes it can't express as a packet
follow a valid empty PUBLISH in the same write (`after_publish`).

Beyond the named cases (harness MQTT-16):
- random mutation: the proxy changes the server's packets as they pass,
  from a seed, while commands flow. `IOTC_HOSTILE_SEEDS` says how many
  seeds, and `IOTC_HOSTILE_SEED_BASE` the first (default 4 from 0; the
  nightly run takes many more, from a new base each night). A failing
  seed is in the test's name, and the journal's `fault.mqtt_mutated`
  records hold each packet's bytes before and after;
- a slow server: its bytes trickle in one at a time, or stop partway
  through a packet with the connection open.
"""

from __future__ import annotations

import json
import os
import struct
import time
from collections.abc import Callable
from dataclasses import dataclass

import pytest

from conftest import BACKOFF_MAX_MS, COMMAND, REPLY, SERIAL, V311, ping, pong
from tiny_test_harness import ExpectationFailed
from tiny_test_harness.mqtt_codec import Packet
from tiny_test_harness.mqtt_proxy import any_mutation

NOISE = f"c2d/{SERIAL}/noise"   # a topic the device didn't subscribe to
KEEP_ALIVE_S = 5   # the shortest the broker allows for a ping timeout (conftest.py)

KEPT, CLOSED, STALLED = "kept", "closed", "stalled"

FAILED = 3                     # iotc_pub_result_t's IOTC_PUB_FAILED
TOO_LARGE, NOT_ALLOWED = 5, 6  # iotc_fail_t's IOTC_FAIL_TOO_LARGE and IOTC_FAIL_NOT_ALLOWED


def text(value: str | bytes) -> bytes:
    """An MQTT UTF-8 string or binary field: its length, then its bytes."""
    data = value.encode() if isinstance(value, str) else value
    return struct.pack("!H", len(data)) + data


def publish(topic: str | bytes, payload: bytes = b"{}", *, props: bytes = b"\x00", packet_id: int | None = None,
            flags: int = 0) -> Packet:
    """A PUBLISH built byte by byte. `props` (MQTT 5 only) is the property
    section as sent, its length first."""
    body = text(topic) + (struct.pack("!H", packet_id) if packet_id is not None else b"")
    return Packet("PUBLISH", flags=flags, body=body + (b"" if V311 else props) + payload)


def after_publish(data: bytes) -> Packet:
    """A valid empty QoS 0 PUBLISH on a topic the device ignores, followed
    by `data` in the same write: bytes that are no packet of their own."""
    body = text(NOISE) + (b"" if V311 else b"\x00")
    return Packet("PUBLISH", flags=0, body=body + data, remaining_length=len(body))


def command(payload: bytes, **fields) -> Packet:
    return Packet("PUBLISH", {"topic": COMMAND, "payload": payload, **fields})


PING = json.dumps(ping("hostile")).encode()


@dataclass
class Case:
    packets: Callable[[], list[Packet]]
    outcome: str            # KEPT, CLOSED or STALLED, for MQTT 5
    outcome_311: str | None  # for MQTT 3.1.1; None: MQTT 5 only
    reaches_app: str | None = None   # what the application answers: "pong", "malformed"; None: nothing


CASES = {
    # --- The fixed header and the protocol's state ---------------------------------------
    "auth_unasked_for": Case(lambda: [Packet("AUTH", {"reason_code": 0x18})], CLOSED, CLOSED),
    "connack_again": Case(lambda: [Packet("CONNACK", {"reason_code": 0})], CLOSED, CLOSED),
    "puback_for_nothing_sent": Case(lambda: [Packet("PUBACK", {"packet_id": 999})], CLOSED, CLOSED),
    "pubrec_for_nothing_sent": Case(lambda: [Packet("PUBREC", {"packet_id": 999})], CLOSED, CLOSED),
    "pubrel_for_nothing_received": Case(lambda: [Packet("PUBREL", {"packet_id": 999})], CLOSED, CLOSED),
    "pubcomp_for_nothing_sent": Case(lambda: [Packet("PUBCOMP", {"packet_id": 999})], CLOSED, CLOSED),
    "suback_for_nothing_sent": Case(lambda: [Packet("SUBACK", {"packet_id": 999, "reason_codes": [0]})], KEPT, KEPT),
    "unsuback_for_nothing_sent": Case(lambda: [Packet("UNSUBACK", {"packet_id": 999, "reason_codes": [0]})],
                                      KEPT, KEPT),
    "puback_with_wrong_flags": Case(lambda: [Packet("PUBACK", {"packet_id": 999}, flags=0x2)], CLOSED, CLOSED),
    "publish_qos_3": Case(lambda: [publish(COMMAND, packet_id=7, flags=0x06)], CLOSED, CLOSED),
    "publish_qos_1_packet_id_0": Case(lambda: [publish(COMMAND, packet_id=0, flags=0x02)], CLOSED, CLOSED),
    "publish_qos_2_above_the_granted": Case(lambda: [command(PING, qos=2, packet_id=7)], KEPT, KEPT, "pong"),
    "pingresp_unasked_for_x50": Case(lambda: [Packet("PINGRESP")] * 50, KEPT, KEPT),
    "subscribe_from_the_server": Case(
        lambda: [Packet("SUBSCRIBE", {"packet_id": 3, "subscriptions": [{"topic_filter": "#"}]})], CLOSED, CLOSED),
    "pingreq_from_the_server": Case(lambda: [Packet("PINGREQ")], CLOSED, CLOSED),
    "disconnect_with_a_code_not_for_it": Case(lambda: [Packet("DISCONNECT", {"reason_code": 0x01})], CLOSED, CLOSED),
    # --- Lengths ---------------------------------------------------------------------------
    "length_longer_than_the_bytes": Case(
        lambda: [Packet("PUBLISH", flags=0, body=text(NOISE) + b"\x00x", remaining_length=200)], STALLED, STALLED),
    "length_shorter_than_the_bytes": Case(
        lambda: [Packet("PUBLISH", flags=0, body=text(NOISE) + b"\x00" + b"x" * 40, remaining_length=10)],
        CLOSED, CLOSED),
    "length_in_5_bytes": Case(lambda: [after_publish(b"\x30\xff\xff\xff\xff\x7f")], CLOSED, CLOSED),
    "length_256_mib": Case(lambda: [after_publish(b"\x30\xff\xff\xff\x7f")], STALLED, STALLED),
    "publish_of_length_0": Case(lambda: [after_publish(b"\x30\x00")], CLOSED, CLOSED),
    "topic_longer_than_the_packet": Case(lambda: [Packet("PUBLISH", flags=0, body=b"\xff\xf0abc")], CLOSED, CLOSED),
    "reserved_packet_type_0": Case(lambda: [after_publish(b"\x00\x00")], CLOSED, CLOSED),
    "1_kib_of_noise": Case(lambda: [after_publish(bytes(range(256)) * 4)], CLOSED, CLOSED),
    # --- MQTT 5's properties ------------------------------------------------------------------
    "unknown_property": Case(lambda: [publish(COMMAND, PING, props=b"\x02\x7f\x00")], CLOSED, None),
    "property_given_twice": Case(lambda: [publish(COMMAND, PING, props=b"\x04\x01\x00\x01\x00")], CLOSED, None),
    "properties_longer_than_the_packet": Case(lambda: [publish(COMMAND, props=b"\x7f\x01\x00")], CLOSED, None),
    "topic_alias_never_set": Case(lambda: [publish(b"", props=b"\x03\x23\x00\x05")], CLOSED, None),
    "topic_alias_0": Case(lambda: [publish(COMMAND, props=b"\x03\x23\x00\x00")], CLOSED, None),
    "subscription_identifier_0": Case(lambda: [publish(COMMAND, props=b"\x02\x0b\x00")], KEPT, None, "malformed"),
    "60_user_properties": Case(   # 600 bytes: within the receive buffer
        lambda: [command(PING, properties={"user_property": [("k", "vvv")] * 60})], KEPT, None, "pong"),
    "utf8_payload_that_isnt": Case(
        lambda: [command(b"\xff\xfe", **({} if V311 else {"properties": {"payload_format_indicator": 1}}))],
        KEPT, KEPT, "malformed"),
    # --- Topics and content -------------------------------------------------------------------
    "topic_not_utf8": Case(lambda: [publish(f"c2d/{SERIAL}/".encode() + b"\xff\xfe")], KEPT, KEPT),
    "topic_with_a_nul_after_the_command_topic": Case(lambda: [publish(COMMAND.encode() + b"\x00x", PING)],
                                                     KEPT, KEPT),
    "topic_with_a_wildcard": Case(lambda: [Packet("PUBLISH", {"topic": f"c2d/{SERIAL}/#", "payload": PING})],
                                  KEPT, KEPT),
    "command_too_large_for_the_buffer": Case(lambda: [command(b"[" * 5000 + b"]" * 5000)], KEPT, KEPT),
    "command_cut_short": Case(lambda: [command(b'{"do":"ping","id":"')], KEPT, KEPT, "malformed"),
    "command_id_of_400_digits": Case(lambda: [command(b'{"do":"ping","id":' + b"9" * 400 + b"}")],
                                     KEPT, KEPT, "malformed"),
    "command_name_with_a_nul": Case(lambda: [command(b'{"do":"p\\u0000ing","id":1}')], KEPT, KEPT, "malformed"),
    # --- Floods -------------------------------------------------------------------------------
    "2000_qos_0_messages": Case(lambda: [Packet("PUBLISH", {"topic": NOISE, "payload": b"x" * 100})] * 2000,
                                KEPT, KEPT),
    "300_qos_1_messages": Case(
        lambda: [Packet("PUBLISH", {"topic": NOISE, "qos": 1, "packet_id": 1 + i, "payload": b"x"}) for i in range(300)],
        KEPT, KEPT),
    "200_malformed_commands": Case(lambda: [command(b"nope")] * 200, KEPT, KEPT, "malformed"),
}


def answers_ping(cloud, ident: str) -> None:
    """The device answers ping(ident): replies to anything sent before are
    passed over."""
    cloud.publish(COMMAND, ping(ident), qos=1)
    for _ in range(300):
        reply = cloud.wait_for_publish(REPLY, timeout=20)
        if reply.json().get("id") == ident:
            pong(reply, ident)
            return
    pytest.fail(f"no answer to ping {ident}")


@pytest.mark.parametrize("name", list(CASES))
def test_a_hostile_packet(name, device, link, mqtt_proxy, cloud):
    case = CASES[name]
    outcome = case.outcome_311 if V311 else case.outcome
    if outcome is None:
        pytest.skip("MQTT 5 only")
    device.start("--keep-alive", KEEP_ALIVE_S)
    device.wait_for_log("app.subscribed", ok=True)

    for packet in case.packets():
        mqtt_proxy.inject(packet)

    if outcome == KEPT:
        device.expect_no_log("conn.failed", duration=1.5)
    elif outcome == CLOSED:
        device.wait_for_log("conn.failed", reason="lost", state="connected", timeout=5)
        device.wait_connected()
    else:
        device.wait_for_log("conn.failed", reason="ping_timeout", timeout=4 * KEEP_ALIVE_S)
        device.wait_connected()

    if case.reaches_app == "pong":
        pong(cloud.wait_for_publish(REPLY), "hostile")
    elif case.reaches_app == "malformed":
        assert cloud.wait_for_publish(REPLY).json() == {"error": "malformed"}
    else:
        cloud.expect_no_publish(REPLY, duration=0.5)
        assert not device.log_events("app.command"), "it reached the application"
    answers_ping(cloud, "after")
    if outcome == KEPT:
        assert not device.log_events("conn.failed")
    assert device.stop().code == 0


# --- CONNACK ----------------------------------------------------------------------------------

@dataclass
class Connack:
    fields: dict            # the CONNACK's fields, over the broker's own
    outcome: str            # CLOSED: refused as a protocol error at connecting; KEPT: connected
    v311: bool = False      # also run with MQTT 3.1.1


CONNACKS = {
    # Values MQTT 5 forbids: a protocol error.
    "receive_maximum_0": Connack({"properties": {"receive_maximum": 0}}, CLOSED),
    "maximum_packet_size_0": Connack({"properties": {"maximum_packet_size": 0}}, CLOSED),
    "maximum_qos_2": Connack({"properties": {"maximum_qos": 2}}, CLOSED),
    "retain_available_2": Connack({"properties": {"retain_available": 2}}, CLOSED),
    "reason_code_not_for_connack": Connack({"reason_code": 0x05}, CLOSED),
    # Larger than the receive buffer.
    "client_identifier_of_4000_bytes": Connack({"properties": {"assigned_client_identifier": "x" * 4000}}, CLOSED),
    "100_user_properties": Connack({"properties": {"user_property": [("k" * 20, "v" * 20)] * 100}}, CLOSED),
    # Allowed, if odd: the device follows them, within its own limits.
    "topic_alias_maximum_65535": Connack({"properties": {"topic_alias_maximum": 65535}}, KEPT),
    "server_keep_alive_65535": Connack({"properties": {"server_keep_alive": 65535}}, KEPT),
    "session_expiry_of_136_years": Connack({"properties": {"session_expiry_interval": 0xFFFFFFFF}}, KEPT),
    "authentication_method_unasked_for": Connack({"properties": {"authentication_method": "SCRAM"}}, KEPT),
}


@pytest.mark.parametrize("name", list(CONNACKS))
def test_a_hostile_connack(name, device, link, mqtt_proxy, cloud):
    case = CONNACKS[name]
    if V311 and not case.v311:
        pytest.skip("MQTT 5 only")
    rule = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start("--keep-alive", KEEP_ALIVE_S)

    held = rule.wait()
    fields = {"session_present": held.fields.get("session_present", False), "reason_code": 0,
              **{k: v for k, v in case.fields.items() if k != "properties"}}
    fields["properties"] = {**(held.fields.get("properties") or {}), **case.fields.get("properties", {})}
    held.replace(Packet("CONNACK", fields))

    if case.outcome == CLOSED:
        device.wait_for_log("conn.failed", reason="lost", state="mqtt_connecting", timeout=5)
    device.wait_connected()   # the next CONNACK is the broker's own
    device.wait_for_log("app.subscribed", ok=True)   # the first connection never subscribed
    answers_ping(cloud, "after")
    if case.outcome == KEPT:
        assert not device.log_events("conn.failed")
    assert device.stop().code == 0


@pytest.mark.parametrize("flags", [0xFE, 0x02])
def test_connack_flags_that_mqtt_reserves(flags, device, link, mqtt_proxy, cloud):
    """Only the lowest bit is Session Present; the others are reserved."""
    rule = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start("--keep-alive", KEEP_ALIVE_S)
    rule.wait().replace(Packet("CONNACK", body=bytes([flags, 0x00]) + (b"" if V311 else b"\x00")))
    device.wait_for_log("conn.failed", reason="lost", state="mqtt_connecting", timeout=5)
    device.wait_connected()
    device.wait_for_log("app.subscribed", ok=True)
    answers_ping(cloud, "after")
    assert device.stop().code == 0


@pytest.mark.skipif(V311, reason="MQTT 5's CONNACK properties")
def test_a_server_too_small_for_the_subscription_is_said_and_the_connection_kept(device, link, mqtt_proxy, cloud):
    """Maximum Packet Size 1: nothing fits. The subscription is refused as
    too large, not sent (cloud-interop.md)."""
    rule = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start("--keep-alive", KEEP_ALIVE_S)
    held = rule.wait()
    held.replace(Packet("CONNACK", {"reason_code": 0, "properties": {**(held.fields.get("properties") or {}),
                                                                     "maximum_packet_size": 1}}))
    device.wait_for_log("app.subscribed", ok=False, why=TOO_LARGE, timeout=10)
    assert not mqtt_proxy.packets("SUBSCRIBE", sender="client")
    device.expect_no_log("conn.failed", duration=1)
    assert device.stop().code == 0


@pytest.mark.skipif(V311, reason="MQTT 5's CONNACK properties")
def test_a_server_of_maximum_qos_0_gets_no_qos_1_and_keeps_the_connection(device, link, mqtt_proxy, cloud):
    """The reply, at QoS 1, fails at the device (cloud-interop.md); it isn't
    sent at QoS 1 to a server that said it can't take it."""
    rule = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start("--keep-alive", KEEP_ALIVE_S)
    held = rule.wait()
    held.replace(Packet("CONNACK", {"reason_code": 0, "properties": {**(held.fields.get("properties") or {}),
                                                                     "maximum_qos": 0}}))
    device.wait_for_log("app.subscribed", ok=True)
    cloud.publish(COMMAND, ping(1), qos=1)
    device.wait_for_log("app.command", command="ping")
    device.wait_for_log("app.published", result=FAILED, why=NOT_ALLOWED)
    cloud.expect_no_publish(REPLY, duration=1)
    assert not [p for p in mqtt_proxy.packets("PUBLISH", sender="client") if p.fields.get("qos", 0) > 0]
    device.expect_no_log("conn.failed", duration=0.5)
    assert device.stop().code == 0


# --- A server that breaks every connection ----------------------------------------------------

def test_a_server_that_breaks_every_connection_is_backed_off_from(device, link, mqtt_proxy):
    """Noise after every CONNACK, for 8 s: the device never loops. Each
    failure has its delay, the backoff's, and the next attempt waits it.
    With MQTT 3.1.1, three connections closed this early count as refused
    (R-17), so the delay grows past the backoff's."""
    rule = mqtt_proxy.intercept("CONNACK", sender="server", count=1000)
    device.start("--keep-alive", KEEP_ALIVE_S)
    connacks = 0
    for _ in range(80):
        try:
            held = rule.wait(timeout=0.1)
        except ExpectationFailed:  # no CONNACK in this tenth of a second
            continue
        connacks += 1
        body = b"\x00\x00" + (b"" if V311 else b"\x00")
        held.replace(Packet("CONNACK", body=body + b"\x00\x00\xff\xff", remaining_length=len(body)))
    rule.cancel()

    failures = device.log_events("conn.failed")
    assert len(failures) >= 3, "the server broke too few connections to tell"
    assert connacks <= 30, f"{connacks} connections in 8 s: a loop"
    for failure in failures:
        assert failure.get("reason") == "lost"
    # Drawn from 0 up to a limit that grows (CONN-3): a single one may be 0.
    delays = [f.get("delay_ms") for f in failures]
    assert min(delays) >= 0 and max(delays) > 0, delays
    if V311:
        assert max(delays) > BACKOFF_MAX_MS, f"never refused: {delays}"
    else:
        assert max(delays) <= BACKOFF_MAX_MS, delays
    device.wait_connected(timeout=15)
    assert device.stop().code == 0


# --- A server whose packets are mutated at random ---------------------------------------------

SEEDS = int(os.environ.get("IOTC_HOSTILE_SEEDS", "4"))
SEED_BASE = int(os.environ.get("IOTC_HOSTILE_SEED_BASE", "0"))
MUTATION_RATE = 0.3   # of the server's packets: enough get through for the session to go on
MUTATION_S = 6.0
# Between two log lines' times, which are when the test read them: a busy
# computer can read the first one late.
READ_LATE_S = 0.2


@pytest.mark.parametrize("seed", range(SEED_BASE, SEED_BASE + SEEDS))
def test_a_server_whose_packets_are_mutated_at_random(seed, device, link, mqtt_proxy, cloud):
    """For 6 s, a third of what the server sends is changed: bits flipped,
    bodies cut or lengthened, lengths broken, packets repeated. Commands
    flow meanwhile. Whatever the device makes of it, it doesn't crash or
    leak, waits the delay it drew after each failure, and once the server is
    honest again, it answers."""
    device.start("--keep-alive", KEEP_ALIVE_S)
    device.wait_for_log("app.subscribed", ok=True)
    connects = len(mqtt_proxy.packets("CONNECT", sender="client"))
    mutation = mqtt_proxy.mutate(any_mutation, sender="server", rate=MUTATION_RATE, seed=seed)
    end = time.monotonic() + MUTATION_S
    n = 0
    while time.monotonic() < end:
        cloud.publish(COMMAND, ping(f"m{n}"), qos=1)
        n += 1
        time.sleep(0.2)
    mutation.cancel()

    assert mutation.records, "nothing was mutated"
    waits_its_delays(device)
    # The delays are random: 15 connections happen, more than 20 hardly ever.
    connects = len(mqtt_proxy.packets("CONNECT", sender="client")) - connects
    assert connects <= 25, f"{connects} connections in {MUTATION_S:g} s: a loop"
    answers_ping_in_the_end(cloud, timeout=6 * KEEP_ALIVE_S)
    assert device.stop().code == 0


def waits_its_delays(device) -> None:
    """After each failure, the next attempt came no sooner than the delay
    the failure was logged with (CONN-3)."""
    failure = None
    for event in device.log_events():
        if event.event == "conn.failed":
            failure = event
        elif failure and event.event == "conn.state" and event.get("state") == "resolving":
            waited = event.record.mono_time - failure.record.mono_time
            delay = failure["delay_ms"] / 1000
            assert waited >= delay - READ_LATE_S, f"tried again after {waited:.3f} s, not {delay:g} s"
            failure = None


def answers_ping_in_the_end(cloud, timeout: float) -> None:
    """The device answers a ping within `timeout`, asked again every 5 s.
    After a hostile spell it may be reconnecting, or stalled on a length
    until its keep-alive ends the connection. And replies whose PUBACKs
    were mangled fill its queue of unacknowledged messages, so it drops
    new replies (`app.not_published`, IOTC_E_FULL) until the server
    acknowledges the old ones."""
    asked: set[str] = set()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        ident = f"after-{len(asked)}"
        asked.add(ident)
        cloud.publish(COMMAND, ping(ident), qos=1)
        until = time.monotonic() + 5
        while (left := until - time.monotonic()) > 0:
            try:
                reply = cloud.wait_for_publish(REPLY, timeout=left)
            except ExpectationFailed:
                break
            if reply.json().get("id") in asked:
                return
    pytest.fail(f"no answer to {len(asked)} pings in {timeout:g} s")


# --- A slow server ----------------------------------------------------------------------------

def test_a_server_that_trickles_its_bytes_is_still_served(device, link, mqtt_proxy, cloud):
    """One byte each 5 ms, each its own TLS record: slow, but within every
    limit, so the device stays connected and answers."""
    mqtt_proxy.pace("server", chunk=1, interval=0.005)
    device.start("--keep-alive", KEEP_ALIVE_S)
    device.wait_for_log("app.subscribed", ok=True, timeout=15)
    answers_ping(cloud, "slow")
    assert not device.log_events("conn.failed")
    assert device.stop().code == 0


def test_a_server_that_stalls_inside_its_connack_is_timed_out(device, link, mqtt_proxy, cloud):
    """Two bytes of the CONNACK, then nothing, with the connection open: the
    device gives up when its CONNACK timeout ends, not never."""
    stall = mqtt_proxy.stall("server", after=2)
    device.start("--keep-alive", KEEP_ALIVE_S)
    device.wait_for_log("conn.failed", reason="connack_timeout", state="mqtt_connecting", timeout=15)
    stall.cancel()
    device.wait_connected(timeout=15)
    device.wait_for_log("app.subscribed", ok=True)
    answers_ping(cloud, "after")
    assert device.stop().code == 0


def test_a_server_that_stalls_inside_a_packet_is_timed_out(device, link, mqtt_proxy, cloud):
    """Three bytes of a command, then nothing, with the connection open: the
    PINGRESP never comes either, so the keep-alive ends the connection."""
    device.start("--keep-alive", KEEP_ALIVE_S)
    device.wait_for_log("app.subscribed", ok=True)
    stall = mqtt_proxy.stall("server", after=3)
    cloud.publish(COMMAND, ping("stalled"), qos=1)
    device.wait_for_log("conn.failed", reason="ping_timeout", state="connected", timeout=4 * KEEP_ALIVE_S)
    stall.cancel()
    device.wait_connected(timeout=15)
    answers_ping(cloud, "after")
    assert device.stop().code == 0


@pytest.mark.skipif(V311, reason="MQTT 5's Server Keep Alive")
@pytest.mark.parametrize("seconds", [0, 65535])
def test_a_server_cant_keep_the_device_from_finding_a_dead_connection(seconds, device, link, mqtt_proxy, cloud):
    """A Server Keep Alive of 0, or of 18 hours, and then a network that brings
    nothing any more: the device's own keep-alive still finds it (CONN-2). It
    publishes nothing meanwhile, so that no missing PUBACK can. Its pings still
    reach the broker, which would otherwise close the connection first."""
    rule = mqtt_proxy.intercept("CONNACK", sender="server")
    device.start("--keep-alive", KEEP_ALIVE_S, "--publish-every", 600_000)
    held = rule.wait()
    held.replace(Packet("CONNACK", {"reason_code": 0, "properties": {**(held.fields.get("properties") or {}),
                                                                     "server_keep_alive": seconds}}))
    device.wait_for_log("app.subscribed", ok=True)
    device.wait_for_log("app.published")   # the first telemetry, at once: nothing waits for a PUBACK
    link.hold("to_client")
    device.wait_for_log("conn.failed", reason="ping_timeout", state="connected", timeout=4 * KEEP_ALIVE_S)
    link.drop_connections()
    link.release()
    device.wait_connected(timeout=15)
    answers_ping(cloud, "after")
    assert device.stop().code == 0


def test_a_server_that_stalls_in_the_tls_handshake_is_timed_out(device, link, mqtt_proxy, cloud):
    """The server takes the ClientHello and answers nothing, with the
    connection open: the device gives up when its TLS deadline ends
    (IOTC_TLS_TIMEOUT_MS, 10 s), not never."""
    link.hold("to_client")
    device.start("--keep-alive", KEEP_ALIVE_S)
    device.wait_for_log("conn.failed", reason="tls", state="tls_handshake", detail="timeout", timeout=15)
    link.release()
    device.wait_for_log("app.subscribed", ok=True, timeout=20)
    answers_ping(cloud, "after")
    assert device.stop().code == 0
