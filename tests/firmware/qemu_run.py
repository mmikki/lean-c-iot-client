#!/usr/bin/env python3
"""Run a firmware in QEMU's mps2-an386, as the device under test.

    qemu_run.py FIRMWARE.axf [QEMU OPTION ...]

UART0's compact log records (LOG-3) are decoded into the JSON lines that
tiny-test-harness reads on standard error, as the Linux PAL prints them;
other lines, such as the board's own, pass through as text. Exits with
QEMU's exit code, which is the firmware's (boards/mps2-an386/board.h).

SIGTERM and SIGINT ask the firmware to stop, as SIGTERM asks iotc-ref: a
byte on UART0, which the reference firmware reads. QEMU is stopped if the
firmware hasn't exited GRACE_S later, or at a second signal.

With QEMU_LAN=PATH, QEMU listens on the socket PATH.qmp, by which lan.py
pulls the board's network cable, and writes the board's packets to PATH.pcap.
"""
import importlib.util
import os
import pathlib
import signal
import subprocess
import sys
import threading

ROOT = pathlib.Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("log_decode", ROOT / "scripts" / "log_decode.py")
log_decode = importlib.util.module_from_spec(spec)
spec.loader.exec_module(log_decode)

GRACE_S = 5  # the firmware's own stop takes 3 s at most, then 2 s to send what is left


def lan(path: str | None) -> list[str]:
    if not path:
        return []
    return ["-nic", "user,id=lan", "-object", f"filter-dump,id=dump,netdev=lan,file={path}.pcap",
            "-qmp", f"unix:{path}.qmp,server=on,wait=off"]


def command(firmware: str, extra: list[str]) -> list[str]:
    return ["qemu-system-arm", "-machine", "mps2-an386", "-cpu", "cortex-m4", "-kernel", firmware,
            "-display", "none", "-monitor", "none", "-serial", "stdio",
            "-semihosting-config", "enable=on,target=native", *lan(os.environ.get("QEMU_LAN")), *extra]


def main(argv: list[str]) -> int:
    contract = log_decode.Contract(log_decode.IDS.read_text())
    qemu = subprocess.Popen(command(argv[1], argv[2:]), stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    asked = threading.Event()

    def stop(signum, frame):
        if asked.is_set():
            qemu.terminate()
            return
        asked.set()
        try:
            assert qemu.stdin is not None
            qemu.stdin.write(b"\n")
            qemu.stdin.flush()
        except OSError:
            pass
        timer = threading.Timer(GRACE_S, qemu.terminate)
        timer.daemon = True
        timer.start()

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    assert qemu.stdout is not None
    for raw in qemu.stdout:
        line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
        record = contract.decode(line)
        out = line if record is None else log_decode.json.dumps(record, separators=(",", ":"))
        print(out, file=sys.stderr, flush=True)
    return qemu.wait()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
