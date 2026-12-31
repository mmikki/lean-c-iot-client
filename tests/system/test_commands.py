"""Commands that come twice, and without end (CMD-2, CMD-3): the reference
application does each once, by its ID, and not too often, and always obeys
the way to the safe state (docs/command-guide.md, section 3)."""

from __future__ import annotations

import time

import pytest
from conftest import COMMAND, REPLY, TELEMETRY, ping
from tiny_test_harness import ExpectationFailed


def led(id, on: bool) -> dict:
    return {"do": "led", "id": id, "on": on}


@pytest.fixture
def ready(device, link, broker, cloud):
    device.start("--io", "sim", "--publish-every", 200)
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    return device


def switched(device) -> list[bool]:
    return [e.get("on") for e in device.log_events("app.led")]


@pytest.mark.emqx
def test_a_command_sent_again_is_done_once_and_gets_the_same_reply(ready, cloud):
    """As the cloud does when a reply is lost. The late one doesn't undo what came
    after it, and the same ID with another content is a fault."""
    for command in (led("c-1", True), led("c-1", True), led("c-2", False), led("c-1", True)):
        cloud.publish(COMMAND, command, qos=1)
        assert cloud.wait_for_publish(REPLY).json() == command
        ready.wait_for_log("app.command")   # the reply can come before the log line
    assert switched(ready) == [True, False]
    cloud.publish(COMMAND, {**led("c-1", True), "for_s": 60}, qos=1)
    assert cloud.wait_for_publish(REPLY).json() == {"do": "led", "id": "c-1", "error": "id_used"}
    ready.wait_for_log("app.command")
    assert switched(ready) == [True, False]


@pytest.mark.emqx
def test_a_retained_command_is_never_done(ready, link, cloud):
    """It is for now, not for whoever subscribes later."""
    cloud.publish(COMMAND, led("c-1", True), qos=1, retain=True)   # to a subscriber it comes as any other
    ready.wait_for_log("app.led", on=True)
    assert ready.stop().code == 0
    ready.start("--io", "sim", "--clean")
    ready.wait_for_log("app.command", command="retained")
    ready.expect_no_log("app.led", duration=0.5)
    cloud.publish(COMMAND, b"", qos=1, retain=True)


@pytest.mark.emqx
@pytest.mark.parametrize("what", ["ping", "led"])
def test_a_flood_with_new_ids_does_not_crowd_out_the_telemetry_or_the_way_to_off(what, ready, cloud):
    """An ID doesn't stop somebody who sends a new one each time. The LED is
    switched on a few times, most commands get no reply, and off is obeyed
    at once although nothing is left to answer it with."""
    cloud.wait_for_publish(TELEMETRY)
    began = time.monotonic()
    for n in range(500):
        cloud.publish(COMMAND, ping(n) if what == "ping" else led(n, True), qos=1)
    cloud.publish(COMMAND, led("stop", False), qos=1)
    ready.wait_for_log("app.led", on=False, timeout=5)

    seen = [cloud.wait_for_publish(TELEMETRY).json()["seq"] for _ in range(15)]
    seconds = time.monotonic() - began
    assert seen == list(range(seen[0], seen[0] + 15))
    assert not ready.log_events("app.not_published")
    replies = []
    while True:
        try:
            replies.append(cloud.wait_for_publish(REPLY, timeout=0.2).json())
        except ExpectationFailed:
            break
    # Six at once, then one a second, and at most one refusal after each. How many of them
    # there was room for is the link's: two wait for their acknowledgement at most.
    assert 2 <= len(replies) <= 2 * (6 + seconds + 1), len(replies)
    assert [r["id"] for r in replies[:2]] == [0, 1] and not any("error" in r for r in replies[:2])
    assert all(r.get("error", "too_often") == "too_often" for r in replies)
    assert switched(ready).count(True) <= 6 + seconds + 1
    logged = [e for e in ready.log_events() if e.event in ("app.command", "app.commands_refused")]
    assert len(logged) <= 3 * (6 + seconds + 1), len(logged)
    # The log says how many, in a line a second: on a slow machine the last is still to come.
    deadline = time.monotonic() + 5
    while (refused := ready.log_events("app.commands_refused")[-1].get("since_start")) <= 400:
        assert time.monotonic() < deadline, refused
        time.sleep(0.1)
    # And it still answers, once there is room.
    time.sleep(1.1)
    cloud.publish(COMMAND, ping("after"), qos=1)
    assert cloud.wait_for_publish(REPLY, timeout=5).json()["id"] == "after"


@pytest.mark.emqx
def test_on_a_slow_link_the_replies_leave_the_telemetry_its_places(device, link, broker, cloud):
    """The client has four for messages that wait for their acknowledgement. Two
    replies take two, however fast the commands come. What can't be answered
    isn't done, but for off, and the cloud sends it again."""
    device.start("--io", "sim", "--publish-every", 1000)
    device.wait_for_log("app.subscribed", filter=COMMAND, ok=True)
    first = cloud.wait_for_publish(TELEMETRY).json()["seq"]
    link.hold("to_server")   # what the device sends is on its way, and nothing of it acknowledged
    for n in range(8):   # fewer than the broker sends without an acknowledgement
        cloud.publish(COMMAND, led(n, True), qos=1)
    cloud.publish(COMMAND, led("stop", False), qos=1)
    device.wait_for_log("app.led", on=False)
    assert switched(device) == [True, True, False]
    time.sleep(1.5)   # one or two readings, for the two places left
    assert not device.log_events("app.not_published")
    link.release()

    assert [cloud.wait_for_publish(REPLY).json() for _ in range(2)] == [led(0, True), led(1, True)]
    assert [cloud.wait_for_publish(TELEMETRY).json()["seq"] for _ in range(3)] == [first + n for n in (1, 2, 3)]
    cloud.publish(COMMAND, led(7, True), qos=1)
    assert cloud.wait_for_publish(REPLY).json() == led(7, True)
