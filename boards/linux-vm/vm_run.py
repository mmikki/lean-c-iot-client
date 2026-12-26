#!/usr/bin/env python3
"""Run the Linux device in QEMU, as the device under test (dut.toml).

    vm_run.py DISK SETTINGS

DISK is the device's, which scripts/linux-vm.sh builds beside its UEFI
firmware. It stays as it is: what the device writes goes to a layer beside
SETTINGS, SETTINGS.qcow2, made at the first start and kept for the next, as a
device's disk is. SETTINGS is mounted read-only at /etc/iotc-ref.

The system's journal comes on its first console, this process's standard
input and output. iotc-ref's JSON lines go to standard error, as
tiny-test-harness reads a device's log; other lines pass through as text.
The kernel's own console goes to SETTINGS.console, and SETTINGS.shell is
the test shell's socket (rootfs, test-shell.service).

If the folder SETTINGS.tpm exists, the device has a TPM: swtpm, whose memory
is that folder. It ends with QEMU, and so loses its power with the device.

SIGTERM shuts the system down, and QEMU then exits with 0. It is stopped if the
system hasn't gone GRACE_S later, or at a second signal. SIGKILL is a power cut:
what the system hadn't written to its disk is lost.

With /dev/kvm the processor is the host's; without it, QEMU's own, several
times slower.
"""
import pathlib
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

GRACE_S = 60
ASK_EVERY_S = 1.0  # early in its start, the system doesn't listen yet
LOG = re.compile(r"\[ *\d+\.\d+\] iotc-ref\[\d+\]: (\{.*\})$")


def tpm(settings: pathlib.Path) -> list[str]:
    """Start the device's TPM, if it has one: QEMU's options for it."""
    memory, port = (settings.with_name(settings.name + end) for end in (".tpm", ".tpm-port"))
    if not memory.is_dir():
        return []
    port.unlink(missing_ok=True)
    # In a session of its own: a signal for the device isn't one for its TPM.
    chip = subprocess.Popen(["swtpm", "socket", "--tpm2", "--tpmstate", f"dir={memory}", "--terminate",
                             "--ctrl", f"type=unixio,path={port}"],
                            stdin=subprocess.DEVNULL, start_new_session=True)  # fmt: skip
    while not port.exists():
        if chip.poll() is not None:
            sys.exit(f"swtpm ended with {chip.returncode}")
        time.sleep(0.01)
    return ["-chardev", f"socket,id=tpm,path={port}", "-tpmdev", "emulator,id=tpm0,chardev=tpm",
            "-device", "tpm-crb,tpmdev=tpm0"]  # fmt: skip


def command(disk: pathlib.Path, settings: pathlib.Path) -> list[str]:
    layer = settings.with_name(settings.name + ".qcow2")
    if not layer.exists():
        subprocess.run(["qemu-img", "create", "-q", "-f", "qcow2", "-F", "raw", "-b", str(disk), str(layer)], check=True)
    # The firmware's own settings, new at each power-on. This firmware writes them as
    # it starts, and after a power cut in its first 0.6 s it hangs at the next
    # start, once. Nothing the tests need is in them.
    uefi = settings.with_name(settings.name + ".uefi")
    shutil.copy(disk.with_name("uefi-vars.fd"), uefi)
    # TEST ONLY: what the device's clock says at the start, such as 1970-01-01T00:00:00.
    clock = settings.with_name(settings.name + ".rtc")
    rtc = ["-rtc", f"base={clock.read_text().strip()}"] if clock.exists() else []
    return [
        "qemu-system-x86_64", "-machine", "q35", "-accel", "kvm", "-accel", "tcg", "-cpu", "max", "-smp", "2", "-m", "512",
        "-nodefaults", "-display", "none",
        "-drive", f"file={disk.with_name('uefi-code.fd')},if=pflash,format=raw,readonly=on",
        "-drive", f"file={uefi},if=pflash,format=raw",
        "-drive", f"file={layer},if=virtio,format=qcow2",
        "-drive", f"file={settings},if=virtio,format=raw,readonly=on",
        "-nic", "user,model=virtio-net-pci",
        "-device", "i6300esb", "-action", "watchdog=reset",
        "-serial", f"file:{settings}.console",
        "-device", "virtio-serial-pci",
        "-chardev", "stdio,id=log,signal=off", "-device", "virtconsole,chardev=log",
        "-chardev", f"socket,id=shell,path={settings}.shell,server=on,wait=off",
        "-device", "virtserialport,chardev=shell,name=test", *rtc, *tpm(settings),
    ]  # fmt: skip


def main(argv: list[str]) -> int:
    disk, settings = (pathlib.Path(p).resolve() for p in argv[1:3])
    qemu = subprocess.Popen(command(disk, settings), stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    assert qemu.stdin is not None and qemu.stdout is not None
    asked, gone = threading.Event(), threading.Event()

    def ask() -> None:
        while not gone.is_set():
            try:
                qemu.stdin.write(b"stop\n")
                qemu.stdin.flush()
            except (OSError, ValueError):
                return
            gone.wait(ASK_EVERY_S)

    def stop(signum, frame) -> None:
        if asked.is_set():
            qemu.terminate()
            return
        asked.set()
        for t in (threading.Thread(target=ask), threading.Timer(GRACE_S, qemu.terminate)):
            t.daemon = True
            t.start()

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    for raw in qemu.stdout:
        line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
        record = LOG.search(line)
        print(record.group(1) if record else line, file=sys.stderr, flush=True)
    code = qemu.wait()
    gone.set()
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv))
