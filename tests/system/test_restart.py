"""An ordered restart (app/ref_maint.h, app/linux; api-design.md, section
35). The test plays systemd: it reads the exit code, starts the program
again, and listens on the notification socket."""

from __future__ import annotations

import os
import shutil
import signal
import socket
import time

import pytest
from conftest import COMMAND, MAINT, logged

RESTART = 3  # app/iotc_ref.c, EXIT_RESTART
# One registration a run: a resend would be left for the next run's.
REGISTERING = ("--register", "--reg-ack-timeout", 30000)


def order(id: str) -> dict:
    return {"op": "restart", "id": id}


@pytest.fixture
def start(device, handler, tmp_path):
    """Start the device; its registration, once it can take an order."""

    def _start(*options) -> dict:
        (tmp_path / "state").mkdir(exist_ok=True)
        device.start(*REGISTERING, "--state-dir", tmp_path / "state", "--io", "sim", *options)
        registration = handler.registration()
        device.wait_for_log("app.subscribed", filter=MAINT, ok=True)
        return registration

    return _start


def came_again(journal, mark: int, timeout: float = 5):
    """A maintenance message the client dropped: before the application has
    subscribed, or before the registration is answered."""
    return journal.wait(
        lambda r: r.type == "log.event" and r.attributes.get("event") in ("mqtt.unmatched", "mqtt.gated")
        and r.attributes.get("topic_len") == len(MAINT), after=mark, timeout=timeout,
    )  # fmt: skip


def reason(registration: dict) -> str | None:
    return registration.get("platform", {}).get("boot", {}).get("reason")


@pytest.mark.emqx
@pytest.mark.parametrize("held", [False, True], ids=["in service", "held"])
def test_an_order_restarts_the_device_once_and_the_registration_says_so(
        held, start, device, link, handler, cloud, journal):
    first = start()
    assert first["app"] == {"version": "1.0.0"} and reason(first) is None
    handler.ack(first["req"])
    device.wait_for_log("app.registered")
    cloud.publish(COMMAND, {"do": "led", "id": "on", "on": True}, qos=1)
    device.wait_for_log("app.led", on=True)
    if held:
        handler.ack(first["req"], "hold", "software 1.0.0 withdrawn")
        device.wait_for_log("app.registration_held")
    mark = journal.last_seq
    cloud.publish(MAINT, order("r-17"), qos=1)
    logged(journal, "app.maintenance", mark, order="restart")
    logged(journal, "app.led", mark, on=False)  # its safe state
    logged(journal, "app.restarting", mark, order="r-17", kept=True)
    device.wait_for_exit(code=RESTART)

    mark = journal.last_seq
    second = start()
    assert second["app"] == {"version": "1.0.0", "last_order": "r-17"} and reason(second) == "reset"
    if held:
        handler.ack(second["req"], "hold", "software 1.0.0 withdrawn")
        device.wait_for_log("app.registration_held")
    else:
        handler.ack(second["req"])
        device.wait_for_log("app.registered")
    cloud.publish(MAINT, order("r-17"), qos=1)
    logged(journal, "app.maintenance", mark, order="done")
    # Acknowledged before the restart: the kept session's broker didn't send it again.
    assert not came_again(journal, mark, timeout=0.1)
    cloud.publish(MAINT, order("r-18"), qos=1)
    device.wait_for_exit(code=RESTART)

    assert start()["app"]["last_order"] == "r-18"
    assert device.stop().code == 0
    after_another_end = start()  # nobody ordered this one: the program can't tell why
    assert after_another_end["app"]["last_order"] == "r-18" and reason(after_another_end) is None


@pytest.mark.parametrize("held", [False, True], ids=["in service", "held"])
def test_orders_with_new_ids_do_not_keep_the_device_restarting(held, start, device, link, handler, cloud, journal):
    """Three at once, then one an hour: what was used is in storage, so a
    restart doesn't clear it (CMD-3). The IDs before the last are known too."""
    answer = ("hold", "withdrawn") if held else ()
    for n in range(3):
        handler.ack(start()["req"], *answer)
        device.wait_for_log("app.registration_held" if held else "app.registered")
        cloud.publish(MAINT, order(f"r-{n}"), qos=1)
        device.wait_for_exit(code=RESTART)
    handler.ack(start()["req"], *answer)
    device.wait_for_log("app.registration_held" if held else "app.registered")
    mark = journal.last_seq
    cloud.publish(MAINT, order("r-0"), qos=1)
    logged(journal, "app.maintenance", mark, order="done")
    for n in range(3, 100):
        cloud.publish(MAINT, order(f"r-{n}"), qos=1)
    logged(journal, "app.orders_refused", mark, since_start=97)   # one line a second at most, or a flood fills the log
    assert len(device.log_events("app.orders_refused")) <= 4
    device.expect_no_log("app.restarting", duration=0.5)
    assert device.stop().code == 0


def test_storage_that_fails_restarts_only_a_device_that_has_run_for_a_while(start, device, link, handler, cloud, tmp_path):
    """It may be what the restart is for. But what can't be stored can't be
    counted, so at once after the start it would be a loop: 10 minutes, or
    --orders-every."""
    registration = start()
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    shutil.rmtree(tmp_path / "state")
    cloud.publish(MAINT, order("r-17"), qos=1)
    device.wait_for_log("app.order_not_kept", order="r-17")
    device.expect_no_log("app.restarting", duration=0.5)
    assert device.stop().code == 0

    registration = start("--orders-every", 1)
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    time.sleep(1)
    shutil.rmtree(tmp_path / "state")
    cloud.publish(MAINT, order("r-17"), qos=1)
    device.wait_for_log("app.restarting", order="r-17", kept=False)
    device.wait_for_exit(code=RESTART)
    again = start()
    assert again["app"] == {"version": "1.0.0"} and reason(again) is None


def test_an_order_whose_acknowledgement_is_lost_is_not_done_again(start, device, link, handler, cloud, journal):
    """Nothing the device sends arrives any more. It restarts all the same,
    and the broker, never answered, sends the order again: before the
    registration is answered, so the client drops it (REG-15)."""
    registration = start()
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    link.hold("to_server")
    cloud.publish(MAINT, order("r-17"), qos=1)
    device.wait_for_exit(code=RESTART, timeout=8)
    link.drop_connections()
    link.release()

    mark = journal.last_seq
    again = start()
    assert came_again(journal, mark)
    assert again["app"]["last_order"] == "r-17"
    handler.ack(again["req"])
    device.wait_for_log("app.registered")
    device.expect_no_log("app.restarting", duration=0.5)


def test_what_is_not_an_order_to_do_changes_nothing(start, device, link, handler, cloud):
    cloud.publish(MAINT, order("r-1"), qos=1, retain=True)  # comes with the subscription, before any answer
    registration = start()
    device.wait_for_log("mqtt.gated", topic_len=len(MAINT))
    handler.ack(registration["req"])
    device.wait_for_log("app.registered")
    for body, what in ((order("r 1"), "malformed"), ({"op": "restart"}, "malformed"), ({"op": "sh", "id": "1"}, "unknown")):
        cloud.publish(MAINT, body, qos=1)
        device.wait_for_log("app.maintenance", order=what)
    device.expect_no_log("app.restarting", duration=0.5)
    assert device.running
    cloud.publish(MAINT, b"", qos=1, retain=True)  # the broker's copy, gone


def test_without_registration_no_order_is_taken(device, link, broker, cloud):
    """Nothing would keep an old one out (REG-15)."""
    device.start()
    device.wait_for_log("app.subscribed", filter=MAINT, ok=True)
    cloud.publish(MAINT, order("r-17"), qos=1)
    device.wait_for_log("app.maintenance", order="unregistered")
    device.expect_no_log("app.restarting", duration=0.5)


@pytest.fixture
def systemd(device):
    """The service manager's end of the notification socket."""
    name = f"iotc-ref-{os.getpid()}-{time.monotonic_ns()}"
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as s:
        s.bind("\0" + name)
        s.settimeout(5)
        device.env = {**(device.env or {}), "NOTIFY_SOCKET": "@" + name, "WATCHDOG_USEC": "900000"}
        yield s


def notified(s: socket.socket, seconds: float) -> list[str]:
    """What comes in the next `seconds`."""
    end, got = time.monotonic() + seconds, []
    while (left := end - time.monotonic()) > 0:
        s.settimeout(left)
        try:
            got.append(s.recv(256).decode())
        except TimeoutError:
            break
    return got


def test_systemds_watchdog_is_fed_only_while_the_loop_runs(systemd, device, link, broker, cloud):
    """Nothing else happens on the connection: the feeding alone wakes the
    loop, three times in each limit of 0.9 s."""
    pid = device.start().attributes["pid"]
    assert systemd.recv(256) == b"READY=1"
    device.wait_connected()
    notified(systemd, 0.5)
    fed = notified(systemd, 3)
    assert set(fed) == {"WATCHDOG=1"} and 6 <= len(fed) <= 12, fed

    os.kill(pid, signal.SIGSTOP)  # a hang
    try:
        notified(systemd, 0.3)
        assert notified(systemd, 1.5) == []
    finally:
        os.kill(pid, signal.SIGCONT)
    assert "WATCHDOG=1" in notified(systemd, 1.5)
    assert device.stop().code == 0


def test_another_process_s_watchdog_is_not_fed(systemd, device, link, broker):
    device.env["WATCHDOG_PID"] = "1"
    device.start()
    assert systemd.recv(256) == b"READY=1"
    device.wait_connected()
    assert notified(systemd, 1) == []
