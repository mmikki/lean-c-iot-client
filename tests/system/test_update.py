"""iotc-ref's side of a signed update (app/linux/ref_update.c; api-design.md,
section 38): the order handed to iotc-update, and what the registration says of
it. The test plays iotc-update, on its socket. What that does with an order
needs a whole system: tests/linux_vm/test_update.py."""

from __future__ import annotations

import socket
import threading

import pytest
from conftest import MAINT, logged

RESTART = 3  # app/iotc_ref.c, EXIT_RESTART
BOOT = "6a1c8a52-6f0e-4b8f-9d5e-0c7a4f0f9a11"


def record(state: str, version: str = "1.3.0", id: str = "u-42") -> bytes:
    return f"{state} {id} {version} B 0 {BOOT}".encode()


class Installer:
    """iotc-update: one request and one reply a connection."""

    def __init__(self, path):
        self.status, self.install, self.works = record("installed", "1.0.0", "u-1"), b"ok", b"ok"
        self.asked: list[str] = []
        self.after_install: bytes | None = None
        self.after_works: bytes | None = None
        self._socket = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self._socket.bind(str(path))
        self._socket.listen(4)
        self._thread = threading.Thread(target=self._serve, daemon=True)
        self._thread.start()

    def _serve(self) -> None:
        while True:
            try:
                connection, _ = self._socket.accept()
            except OSError:
                return
            with connection:
                request = connection.recv(192).decode()
                reply = self.status
                if request != "status":
                    self.asked.append(request)
                    reply = self.works if request == "works" else self.install
                    after = self.after_works if request == "works" else self.after_install
                    self.status = after or self.status
                if reply:
                    connection.send(reply)

    def close(self) -> None:
        self._socket.shutdown(socket.SHUT_RDWR)
        self._socket.close()
        self._thread.join(5)


@pytest.fixture
def installer(tmp_path):
    installer = Installer(tmp_path / "update.sock")
    yield installer
    installer.close()


@pytest.fixture
def start(device, handler, tmp_path, installer):
    def _start() -> dict:
        (tmp_path / "state").mkdir(exist_ok=True)
        device.start("--register", "--reg-ack-timeout", 30000, "--state-dir", tmp_path / "state",
                     "--update-socket", tmp_path / "update.sock")  # fmt: skip
        registration = handler.registration()
        device.wait_for_log("app.subscribed", filter=MAINT, ok=True)
        return registration

    return _start


def order(version: str = "1.3.0") -> dict:
    return {"op": "update", "id": "u-42", "version": version}


def report(result: str, version: str = "1.3.0", id: str = "u-42") -> dict:
    return {"id": id, "version": version, "result": result}


@pytest.mark.parametrize("held", [False, True], ids=["in service", "held"])
def test_an_order_is_handed_on_once_and_ends_in_a_restart(held, start, installer, device, link, handler, cloud, journal):
    first = start()
    assert first["app"]["update"] == report("installed", "1.0.0", "u-1")
    handler.ack(first["req"], *(("hold", "old") if held else ()))
    device.wait_for_log("app.registration_held" if held else "app.registered")
    installer.after_install = record("installing")
    mark = journal.last_seq
    cloud.publish(MAINT, order(), qos=1)
    logged(journal, "app.updating", mark, order="u-42", version="1.3.0", kept=True)
    logged(journal, "app.update", mark, result="installing")
    cloud.publish(MAINT, order(), qos=1)
    logged(journal, "app.maintenance", mark, order="done")
    installer.status = record("restart")
    logged(journal, "app.restarting", mark, order="u-42")
    device.wait_for_exit(code=RESTART)
    assert installer.asked == ["install u-42 1.3.0"]


def test_a_system_on_trial_works_once_the_cloud_has_answered(start, installer, device, link, handler, journal):
    installer.status, installer.after_works = record("trial"), record("installed")
    first = start()
    assert first["app"]["update"] == report("trial")
    assert installer.asked == []  # connected, but not answered
    handler.ack(first["req"])
    logged(journal, "app.update", 0, result="installed")
    assert installer.asked == ["works"]
    assert handler.registration()["app"]["update"] == report("installed")


def test_a_result_the_registration_has_already_is_not_registered_again(
        start, installer, device, link, handler, cloud, journal):
    """The device is away when the update fails. Its next registration says so, and is the only one."""
    first = start()
    handler.ack(first["req"])
    device.wait_for_log("app.registered")
    installer.after_install = record("installing")
    cloud.publish(MAINT, order(), qos=1)
    logged(journal, "app.update", 0, result="installing")
    mark = journal.last_seq
    link.refuse_connections()
    link.drop_connections()
    installer.status = record("failed")
    logged(journal, "app.update", mark, result="failed")
    link.accept_connections()
    second = handler.registration()
    assert second["app"]["update"] == report("failed")
    handler.ack(second["req"])
    logged(journal, "app.registered", mark)
    mark = journal.last_seq
    with pytest.raises(AssertionError):
        logged(journal, "conn.closed", mark, timeout=1.5)


def test_a_result_that_comes_after_the_registration_was_sent_is_registered(
        start, installer, device, link, handler, journal):
    """But before the cloud's answer, which is to the registration without it."""
    installer.status = record("installing")
    first = start()
    assert first["app"]["update"] == report("installing")
    installer.status = record("failed")
    logged(journal, "app.update", 0, result="failed")
    handler.ack(first["req"])
    assert handler.registration()["app"]["update"] == report("failed")


def test_an_order_that_is_not_taken_changes_nothing(start, installer, device, link, handler, cloud, journal):
    installer.install = b"busy"
    first = start()
    handler.ack(first["req"])
    device.wait_for_log("app.registered")
    mark = journal.last_seq
    cloud.publish(MAINT, order(), qos=1)
    logged(journal, "app.update_not_taken", mark, order="u-42")
    installer.install, installer.after_install = b"ok", record("refused")  # it can be ordered again
    cloud.publish(MAINT, order(), qos=1)
    logged(journal, "app.updating", mark, order="u-42")
    assert handler.registration()["app"]["update"] == report("refused")
