"""serial_run.py, the bench's runner for a board (architecture, section
10.3), without a board: a pseudo-terminal is its serial port, and a fake
probe-rs records what it was asked. The test writes the board's side.
"""

from __future__ import annotations

import json
import os
import pty
import signal
import subprocess
import sys
import time
from pathlib import Path

RUNNER = Path(__file__).with_name("serial_run.py")
FAKE = """#!/bin/sh
echo "$@" >> "$PROBE_LOG"
"""


class Board:
    """The runner on a pseudo-terminal; the test is the board."""

    def __init__(self, tmp_path: Path, *loads: str):
        self.master, slave = pty.openpty()
        port = os.ttyname(slave)
        os.close(slave)  # the runner opens it by name
        fake = tmp_path / "probe-rs"
        fake.write_text(FAKE)
        fake.chmod(0o755)
        self.calls = tmp_path / "calls"
        self.calls.touch()
        resets = self.count("reset")
        firmware = tmp_path / "fw.axf"
        if not firmware.exists():
            firmware.write_bytes(b"\x7fELF firmware")
        env = {**os.environ, "PROBE_RS": str(fake), "PROBE_LOG": str(self.calls),
               "IOTC_BENCH_STATE": str(tmp_path / "state.json")}  # fmt: skip
        args = ["--chip", "STM32C5A3ZGT6", "--port", port, "--probe", "0483:3754:SN1"]
        for load in loads:
            args += ["--load", load]
        self.process = subprocess.Popen([sys.executable, "-I", str(RUNNER), *args, str(firmware)],
                                        stderr=subprocess.PIPE, env=env)  # fmt: skip
        self.wait_for_call("reset", resets)

    def count(self, command: str) -> int:
        return sum(line.startswith(command) for line in self.calls.read_text().splitlines())

    def wait_for_call(self, command: str, before: int, timeout: float = 10) -> None:
        """Until probe-rs has been asked `command` once more than `before`."""
        deadline = time.monotonic() + timeout
        while self.count(command) <= before:
            assert self.process.poll() is None, self.process.stderr.read()
            assert time.monotonic() < deadline, f"no probe-rs {command}"
            time.sleep(0.02)

    def say(self, text: str) -> None:
        os.write(self.master, text.encode())

    def read(self, timeout: float = 5) -> bytes:
        os.set_blocking(self.master, False)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            try:
                return os.read(self.master, 100)
            except BlockingIOError:
                time.sleep(0.02)
        return b""

    def finish(self) -> tuple[int, list[str]]:
        code = self.process.wait(timeout=10)
        lines = self.process.stderr.read().decode().splitlines()
        os.close(self.master)
        return code, lines


def test_flashes_resets_decodes_and_exits_with_the_boards_code(tmp_path):
    board = Board(tmp_path, f"{tmp_path / 'fw.axf'}@0x080f0000")
    board.say("boot: hello\r\n~I 0102 2=5 3=0\r\nboard: exit 3\r\n")
    code, lines = board.finish()
    assert code == 3
    assert lines[0] == "boot: hello"
    assert json.loads(lines[1])["event"] == "conn.state"
    calls = board.calls.read_text().splitlines()
    assert calls[0].startswith("download --chip STM32C5A3ZGT6 --non-interactive --probe 0483:3754:SN1")
    assert calls[0].endswith("fw.axf") and "--base-address" not in calls[0]
    assert "--binary-format bin --base-address 0x80f0000" in calls[1]
    assert calls[2].startswith("reset")


def test_an_image_already_in_flash_isnt_written_again(tmp_path):
    for _ in range(2):
        board = Board(tmp_path)
        board.say("board: exit 0\n")
        assert board.finish()[0] == 0
    downloads = [c for c in board.calls.read_text().splitlines() if c.startswith("download")]
    assert len(downloads) == 1


def test_an_image_for_ram_is_written_at_every_start_after_the_flash(tmp_path):
    """RAM loses it with the power, and probe-rs uses RAM to write flash."""
    settings, other = tmp_path / "settings.area", tmp_path / "other.bin"
    settings.write_bytes(b"IOTS")
    for content in (b"one", b"one", b"two"):
        other.write_bytes(content)
        board = Board(tmp_path, f"{settings}@0x2003e000", f"{other}@0x080f0000")
        board.say("board: exit 0\n")
        assert board.finish()[0] == 0
    calls = [c.split()[-1].rsplit("/")[-1] if c.startswith("download") else "reset"
             for c in board.calls.read_text().splitlines()]  # fmt: skip
    assert calls == ["fw.axf", "other.bin", "settings.area", "reset",
                     "settings.area", "reset",
                     "other.bin", "settings.area", "reset"]  # fmt: skip


def test_sigterm_asks_the_firmware_to_stop(tmp_path):
    board = Board(tmp_path)
    board.process.send_signal(signal.SIGTERM)
    assert board.read() == b"\n"
    board.say("~I 0102 2=5 3=0\nboard: exit 0\n")
    code, lines = board.finish()
    assert code == 0 and len(lines) == 1


def test_a_second_signal_gives_up(tmp_path):
    board = Board(tmp_path)
    board.process.send_signal(signal.SIGTERM)
    assert board.read() == b"\n"
    board.process.send_signal(signal.SIGTERM)
    assert board.finish()[0] == 143
