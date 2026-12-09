"""7b: the FreeRTOS PAL in QEMU (firmware/test_pal.c), over QEMU's user
network to a peer, a closed port and a DNS server on this host.
"""

import os
import re
import secrets
import socket

import area
from conftest import Firmware
from dns_server import DnsServer
from peer import Peer

TESTS = 21  # RUN_TEST()s in firmware/test_pal.c


def closed_port() -> int:
    """A port where nothing listens: the system's choice, then let go."""
    with socket.create_server(("127.0.0.1", 0)) as s:
        return s.getsockname()[1]


def test_the_freertos_pal(journal, tmp_path):
    with DnsServer(journal, {"broker.test": "192.0.2.10",
                             "a-rather-long-device-endpoint-name.iot.region-1.broker.test": "192.0.2.11"},
                   port=53) as dns, Peer(journal) as peer:  # fmt: skip
        settings = area.loader(tmp_path / "settings.bin", area.SETTINGS_MAGIC, area.SETTINGS_ADDR, {
            area.SEED: secrets.token_bytes(32),
            area.FIRST_OWN: peer.port,
            area.FIRST_OWN + 1: closed_port(),
        })  # fmt: skip
        with Firmware(journal, "test_pal", *settings) as fw:
            fw.start()
            fw.wait_for_line(" Tests ", timeout=60)  # Unity's summary
            lines = [r.attributes["line"] for r in fw.log_lines()]
            results = [m.groups() for m in (re.match(r"\S*test_pal\.c:\d+:(\w+):(PASS|FAIL.*)", s) for s in lines) if m]
            failed = [r for r in results if r[1] != "PASS"]
            fw.wait_for_exit(timeout=10, code=len(failed))  # the exit code counts the failures

    assert not failed, failed
    assert len(results) == TESTS, os.linesep.join(lines)

    # A close at once still sent what was queued, then FIN.
    assert {"received": "bye!!", "end": "eof"} in peer.connections()
    # Each lookup by name went to the DNS server.
    assert {"host": "broker.test", "type": "A", "answered": True} in dns.queries()
