"""A hostile or broken MQTT server against the device's own software
(docs/test-strategy.md, section 6): the packets and CONNACKs of
tests/system/test_hostile_server.py, with the same outcomes, here on the
Cortex-M4 build with the FreeRTOS PAL, Plus-TCP and the token, in the
memory a device has. A fault, a failed assertion, a full heap or an
overflowed stack ends the firmware with a code of its own
(boards/mps2-an386/startup.c), so the clean stop at the end of each test
shows there was none.

A boot and a TLS handshake take the emulated device seconds, so a test
sends its cases one after the other to one running device. That also shows
that no case leaves behind what breaks the next. The message of a failure
names its case.

With the measurement firmware (scripts/memory.sh firmware), Mbed TLS's pool
and FreeRTOS's heap must also be, at the last connection, as they were at
the second (MEM-4).
"""

from __future__ import annotations

import os
import time

import pytest
from system_conftest import BACKOFF_MAX_MS, COMMAND, REPLY, ping, pong
from test_hostile_server import CASES, CLOSED, CONNACKS, KEEP_ALIVE_S, KEPT, MUTATION_RATE, STALLED
from test_memory import ONE_SOCKET

from tiny_test_harness import ExpectationFailed
from tiny_test_harness.mqtt_codec import Packet
from tiny_test_harness.mqtt_proxy import any_mutation

pytestmark = pytest.mark.needs("exit")

MEASURED = os.environ.get("IOTC_FW_MEASURE") == "1"
MALFORMED = {"error": "malformed"}


def start(device) -> None:
    device.start(keep_alive=KEEP_ALIVE_S)
    device.wait_for_log("app.subscribed", ok=True, timeout=20)


def replies_until_pong(cloud, ident: str, case: str = "", timeout: float = 20) -> list[dict]:
    """Ask for ping(ident), and again every 5 s, as a flood of replies may
    fill the application's slots. What the device replied before it. Then the
    time that gives those replies back: 6 at once, and one a second
    (app/ref_commands.c)."""
    before = []
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        cloud.publish(COMMAND, ping(ident), qos=1)
        until = min(time.monotonic() + 5, deadline)
        while (left := until - time.monotonic()) > 0:
            try:
                reply = cloud.wait_for_publish(REPLY, timeout=left)
            except ExpectationFailed:
                break
            if reply.json() == {**ping(ident), "error": "too_often"}:  # the case used up the replies
                time.sleep(1.1)
                break
            if reply.json().get("id") == ident:
                pong(reply, ident)
                time.sleep(1.1 * min(1 + len(before), 6))
                return before
            before.append(reply.json())
    pytest.fail(f"{case}: no answer to ping {ident} in {timeout:g} s, but {before[-3:]}")


def nothing_reached_the_application(cloud, n: int, name: str) -> None:
    """After a connection that ended: the reply to ping n comes, and before
    it at most those to earlier pings again, as QoS 1 asks for each whose
    PUBACK the device had not read when a connection ended. Two short
    connections in a row leave two. They come in the order of the pings
    (MQTT-4.6.0-1)."""
    replies = [r.get("id") for r in replies_until_pong(cloud, f"after-{n}", name)]
    earlier = [f"after-{i}" for i in range(n)]
    assert all(r in earlier for r in replies), f"{name}: it reached the application: {replies}"
    again = [earlier.index(r) for r in replies]
    assert again == sorted(set(again)), f"{name}: sent again out of order: {replies}"


def backed_off(delays: list[int]) -> None:
    """Each delay is drawn from 0 up to a limit (CONN-3): a single one may be
    0, but not all."""
    assert min(delays) >= 0 and 0 < max(delays) <= BACKOFF_MAX_MS, delays


def stops_as_it_started(device) -> None:
    """A clean stop: no fault, and with the measurement firmware, nothing
    left in the pool or the heap."""
    assert device.stop(timeout=10).code == 0
    if MEASURED:
        connected = [m for m in device.log_events("app.memory") if m.get("when") == "connected"]
        second, last = connected[min(1, len(connected) - 1)], connected[-1]   # the first imports the token's key too
        for k in ("pool_used", "pool_blocks"):
            assert last.get(k) == second.get(k), k
        # The old socket may still be closing at either.
        assert last.get("heap_used") <= second.get("heap_used") + ONE_SOCKET


def cases(outcome: str) -> dict:
    return {name: case for name, case in CASES.items() if case.outcome == outcome}


def test_packets_the_device_outlives_on_the_same_connection(device, link, mqtt_proxy, cloud):
    start(device)
    failed = len(device.log_events("conn.failed"))   # a first attempt may fail, as on any network
    for n, (name, case) in enumerate(cases(KEPT).items()):
        for packet in case.packets():
            mqtt_proxy.inject(packet)
        replies = replies_until_pong(cloud, f"after-{n}", name)
        if case.reaches_app == "pong":
            assert [r.get("id") for r in replies] == ["hostile"], (name, replies)
        elif case.reaches_app == "malformed":
            assert replies and all(r == MALFORMED for r in replies), (name, replies)
        else:
            assert not replies, (name, replies)
        assert len(device.log_events("conn.failed")) == failed, f"{name}: the connection was lost"
    stops_as_it_started(device)


def test_packets_that_end_the_connection(device, link, mqtt_proxy, cloud):
    """Each is a protocol error: the device closes the connection, backs off
    and connects again."""
    start(device)
    delays = []
    for n, (name, case) in enumerate(cases(CLOSED).items()):
        for packet in case.packets():
            mqtt_proxy.inject(packet)
        failure = device.wait_for_log("conn.failed", timeout=10)
        assert (failure.get("reason"), failure.get("state")) == ("lost", "connected"), name
        delays.append(failure.get("delay_ms"))
        device.wait_connected()
        nothing_reached_the_application(cloud, n, name)
    backed_off(delays)
    stops_as_it_started(device)


def test_packets_that_never_end(device, link, mqtt_proxy, cloud):
    """The keep-alive ends the connection."""
    start(device)
    for n, (name, case) in enumerate(cases(STALLED).items()):
        for packet in case.packets():
            mqtt_proxy.inject(packet)
        failure = device.wait_for_log("conn.failed", timeout=4 * KEEP_ALIVE_S)
        assert failure.get("reason") == "ping_timeout", name
        device.wait_connected()
        nothing_reached_the_application(cloud, n, name)
    stops_as_it_started(device)


def test_hostile_connacks_one_after_the_other(device, link, mqtt_proxy, cloud):
    """Every CONNACK that MQTT forbids or that is larger than the buffer:
    each refused, with a delay, and the next attempt gets the next one."""
    refused = {name: case.fields for name, case in CONNACKS.items() if case.outcome == CLOSED}
    rule = mqtt_proxy.intercept("CONNACK", sender="server", count=len(refused) + 2)
    device.start(keep_alive=KEEP_ALIVE_S)
    delays = []

    def refuses(name: str, packet) -> None:
        held = rule.wait(timeout=20)
        held.replace(packet(held.fields))
        failure = device.wait_for_log("conn.failed", state="mqtt_connecting", timeout=10)
        assert failure.get("reason") == "lost", name
        delays.append(failure.get("delay_ms"))

    for name, fields in refused.items():
        refuses(name, lambda own, fields=fields: Packet("CONNACK", {
            "session_present": own.get("session_present", False), "reason_code": 0, **fields,
            "properties": {**(own.get("properties") or {}), **fields.get("properties", {})}}))
    for flags in (0xFE, 0x02):   # only the lowest bit is Session Present
        refuses(f"flags {flags:#x}", lambda own, flags=flags: Packet("CONNACK", body=bytes([flags, 0x00, 0x00])))
    backed_off(delays)
    device.wait_for_log("app.subscribed", ok=True, timeout=20)   # the next is the broker's own
    assert not replies_until_pong(cloud, "after")
    stops_as_it_started(device)


@pytest.mark.parametrize("seed", [0, 1])
def test_a_server_whose_packets_are_mutated_at_random(seed, device, link, mqtt_proxy, cloud):
    """As in the system tests, whose nightly run takes many more seeds: for
    6 s a third of what the server sends is changed, while commands flow."""
    start(device)
    connects = len(mqtt_proxy.packets("CONNECT", sender="client"))
    mutation = mqtt_proxy.mutate(any_mutation, sender="server", rate=MUTATION_RATE, seed=seed)
    end = time.monotonic() + 6
    n = 0
    while time.monotonic() < end:
        cloud.publish(COMMAND, ping(f"m{n}"), qos=1)
        n += 1
        time.sleep(0.2)
    mutation.cancel()
    assert mutation.records, "nothing was mutated"
    connects = len(mqtt_proxy.packets("CONNECT", sender="client")) - connects
    assert connects <= 15, f"{connects} connections in 6 s: a loop"
    replies_until_pong(cloud, "after", timeout=6 * KEEP_ALIVE_S)
    stops_as_it_started(device)


def test_a_server_that_trickles_its_bytes_is_still_served(device, link, mqtt_proxy, cloud):
    """One byte each 5 ms, each its own TLS record and TCP segment, through
    the device's few network buffers."""
    mqtt_proxy.pace("server", chunk=1, interval=0.005)
    start(device)
    failed = len(device.log_events("conn.failed"))
    assert not replies_until_pong(cloud, "slow")
    assert len(device.log_events("conn.failed")) == failed
    stops_as_it_started(device)


def test_a_server_that_stalls_is_timed_out(device, link, mqtt_proxy, cloud):
    """With the connection held open: inside a packet, then inside the next
    connection's CONNACK, then before the TLS handshake's first answer."""
    start(device)
    stall = mqtt_proxy.stall("server", after=3)
    cloud.publish(COMMAND, ping("stalled"), qos=1)
    device.wait_for_log("conn.failed", reason="ping_timeout", state="connected", timeout=4 * KEEP_ALIVE_S)
    device.wait_for_log("conn.failed", reason="connack_timeout", state="mqtt_connecting", timeout=20)
    link.hold("to_client")
    device.wait_for_log("conn.failed", reason="tls", state="tls_handshake", detail="timeout", timeout=30)
    stall.cancel()
    link.release()
    device.wait_connected(timeout=30)
    replies_until_pong(cloud, "after")
    stops_as_it_started(device)
