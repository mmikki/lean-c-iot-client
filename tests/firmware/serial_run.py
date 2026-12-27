#!/usr/bin/env python3
"""Run a firmware on a board with a debug probe and a serial log, as the
device under test (architecture, section 10.3).

    serial_run.py --chip CHIP [--port PORT] [--probe SELECTOR]
                  [--load IMAGE@ADDRESS ...] FIRMWARE.axf

What qemu_run.py does for QEMU, for a board on the bench, such as the
NUCLEO-C5A3ZG through its ST-LINK (boards/nucleo-c5a3zg/dut.toml):

1. Flashes the firmware, and each --load image at its address, with
   probe-rs. An image already in flash, as this runner last wrote it, isn't
   written again, to spare the flash: a record of what was written is kept
   in IOTC_BENCH_STATE, by default ~/.cache/iotc-bench/CHIP.json. An image
   for RAM, as the settings and token areas are, is written at every start,
   as the board may have lost it with its power; and after those for flash,
   as probe-rs uses RAM to write them.
2. Opens the serial port, raw at 115200 baud, then resets the board.
3. Decodes the compact log records (LOG-3) into the JSON lines that
   tiny-test-harness reads on standard error; other lines pass through as
   text.
4. Exits with the firmware's exit code when the board prints its exit
   line, `board: exit N`, which a board's board_exit() writes where QEMU's
   uses semihosting.

SIGTERM and SIGINT ask the firmware to stop, as qemu_run.py does: a
newline on the serial port, which the reference firmware reads. Without
an exit line GRACE_S later, or at a second signal, the runner exits with
143 and leaves the board running; the next start resets it.

The bench's own names come from its environment, so the DUT file needs
none: IOTC_BENCH_PORT for the serial port, such as
/dev/serial/by-id/usb-STMicroelectronics_STLINK-V3_..., and probe-rs's
PROBE_RS_PROBE for the probe, VID:PID:SERIAL. PROBE_RS names the probe-rs
executable. Delete IOTC_BENCH_STATE's file after flashing the board by
hand, so the next start writes everything again.

The serial port is opened with termios, so this runs on Linux with the
standard library alone.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import pathlib
import re
import select
import signal
import subprocess
import sys
import termios
import time
import tty

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("log_decode", ROOT / "scripts" / "log_decode.py")
log_decode = importlib.util.module_from_spec(spec)
spec.loader.exec_module(log_decode)

GRACE_S = 5  # as qemu_run.py's: the firmware's own stop takes 3 s at most
EXIT = re.compile(r"^board: exit (-?[0-9]+)$")
RAM = range(0x20000000, 0x40000000)  # a Cortex-M's, by its architecture
STOPPED = 143  # 128 + SIGTERM, when the firmware didn't say how it ended


def probe_rs(args: argparse.Namespace, *command: str) -> None:
    base = [os.environ.get("PROBE_RS", "probe-rs"), command[0], "--chip", args.chip, "--non-interactive"]
    if args.probe:
        base += ["--probe", args.probe]
    result = subprocess.run([*base, *command[1:]], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode != 0:
        output = result.stdout.decode(errors="replace").strip()
        raise SystemExit(f"serial_run: probe-rs {command[0]} failed ({result.returncode}): {output}")


def state_path(chip: str) -> pathlib.Path:
    if "IOTC_BENCH_STATE" in os.environ:
        return pathlib.Path(os.environ["IOTC_BENCH_STATE"])
    return pathlib.Path.home() / ".cache" / "iotc-bench" / f"{chip}.json"


def flash(args: argparse.Namespace) -> None:
    """The firmware, then each image, unless the flash has it already. Those
    for RAM last, and always."""
    path = state_path(args.chip)
    try:
        written = json.loads(path.read_text())
    except (OSError, ValueError):
        written = {}

    def download(image: str, address: int | None) -> None:
        extra = [] if address is None else ["--binary-format", "bin", "--base-address", f"{address:#x}"]
        probe_rs(args, "download", "--connect-under-reset", "--disable-progressbars", *extra, image)

    for image, address in [(args.firmware, None), *(load for load in args.load if load[1] not in RAM)]:
        key = "elf" if address is None else f"{address:#x}"
        digest = hashlib.sha256(pathlib.Path(image).read_bytes()).hexdigest()
        if written.get(key) == digest:
            continue
        written.pop(key, None)  # unknown until it is written
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(written))
        download(image, address)
        written[key] = digest
        path.write_text(json.dumps(written))
    for image, address in args.load:
        if address in RAM:
            download(image, address)


def open_port(port: str) -> int:
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
    tty.setraw(fd)
    attrs = termios.tcgetattr(fd)
    attrs[4] = attrs[5] = termios.B115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    termios.tcflush(fd, termios.TCIFLUSH)
    return fd


def image(text: str) -> tuple[str, int]:
    file, _, address = text.rpartition("@")
    if not file:
        raise argparse.ArgumentTypeError(f"{text}: expected IMAGE@ADDRESS")
    return file, int(address, 0)


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--chip", required=True, help="probe-rs's name for it, such as STM32C5A3ZGT6")
    parser.add_argument("--port", default=os.environ.get("IOTC_BENCH_PORT"),
                        help="the board's serial port; default: IOTC_BENCH_PORT")
    parser.add_argument("--probe", help="probe-rs's probe selector, VID:PID:SERIAL; default: PROBE_RS_PROBE")
    parser.add_argument("--load", type=image, action="append", default=[], metavar="IMAGE@ADDRESS")
    parser.add_argument("firmware")
    args = parser.parse_args(argv[1:])
    if not args.port:
        parser.error("no serial port: --port or IOTC_BENCH_PORT")

    contract = log_decode.Contract(log_decode.IDS.read_text())
    flash(args)
    fd = open_port(args.port)
    signals: list[int] = []
    signal.signal(signal.SIGTERM, lambda signum, frame: signals.append(signum))
    signal.signal(signal.SIGINT, lambda signum, frame: signals.append(signum))
    probe_rs(args, "reset", "--connect-under-reset")

    asked_at = None
    pending = b""
    while True:
        if signals:
            if asked_at is not None and len(signals) > 1:
                return STOPPED
            if asked_at is None:
                asked_at = time.monotonic()
                os.write(fd, b"\n")
        if asked_at is not None and time.monotonic() - asked_at > GRACE_S:
            return STOPPED
        try:
            ready, _, _ = select.select([fd], [], [], 0.1)
            data = os.read(fd, 4096) if ready else b""
        except InterruptedError:
            continue
        except OSError as error:
            print(f"serial_run: {args.port}: {error}", file=sys.stderr, flush=True)
            return 1
        if ready and not data:
            print(f"serial_run: {args.port} closed", file=sys.stderr, flush=True)
            return 1
        pending += data
        *lines, pending = re.split(rb"\r\n|\r|\n", pending)
        for raw in lines:
            line = raw.decode("utf-8", errors="replace")
            if not line:
                continue
            done = EXIT.match(line)
            if done:
                return int(done.group(1))
            record = contract.decode(line)
            out = line if record is None else json.dumps(record, separators=(",", ":"))
            print(out, file=sys.stderr, flush=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
