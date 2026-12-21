"""The reference application's own log lines (app.*): each in one write.

stdio writes an unbuffered stderr in pieces of 128 bytes, so a longer line
took several writes, and a device killed between two of them left a line
cut short, which breaks the log contract: CI saw it once, in
test_the_will_is_published_when_the_device_is_killed. Each line now goes in
one write, as the PAL's own do.

A socket of datagrams as the device's stderr keeps the bounds of each
write, so the test sees them without having to kill the device at the
right moment.
"""

import json
import socket
import subprocess

from conftest import IOTC_REF


def test_an_app_log_line_longer_than_128_bytes_is_one_write():
    ours, theirs = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    with ours, theirs:
        # No options: app.config_error, whose line is longer than 128 bytes.
        result = subprocess.run([str(IOTC_REF)], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                stderr=theirs.fileno(), timeout=10, check=False)  # fmt: skip
        theirs.close()
        writes = []
        ours.settimeout(1)
        while True:
            data = ours.recv(65536)
            if not data:
                break
            writes.append(data)
    assert result.returncode == 2
    assert len(writes) == 1, writes
    line = writes[0]
    assert len(line) > 128 and line.endswith(b"\n"), line
    event = json.loads(line)
    assert event["event"] == "app.config_error"
