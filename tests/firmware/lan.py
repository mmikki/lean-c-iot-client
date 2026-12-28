"""The board's network in QEMU, for a test: its cable, and its packets
(qemu_run.py, QEMU_LAN)."""

from __future__ import annotations

import json
import socket
from pathlib import Path


class Lan:
    def __init__(self, path: Path):
        self.path = path

    def cable(self, plugged_in: bool) -> None:
        """Pull the cable, or put it back, as the board's Ethernet
        controller sees it."""
        with socket.socket(socket.AF_UNIX) as s:
            s.settimeout(5)
            s.connect(f"{self.path}.qmp")
            with s.makefile("rw") as qmp:
                qmp.readline()   # its greeting
                for command, arguments in (("qmp_capabilities", {}), ("set_link", {"name": "lan", "up": plugged_in})):
                    qmp.write(json.dumps({"execute": command, "arguments": arguments}) + "\n")
                    qmp.flush()
                    answer = json.loads(qmp.readline())
                    while "event" in answer:
                        answer = json.loads(qmp.readline())
                    assert "return" in answer, answer

    def frames(self) -> list[tuple[str, int]]:
        """Those the board has sent and received: "tcp", "udp", "arp" or
        "other", and their length."""
        data = Path(f"{self.path}.pcap").read_bytes()
        found, at = [], 24   # after the file's header
        while at + 16 <= len(data):
            length = int.from_bytes(data[at + 8:at + 12], "little")
            frame = data[at + 16:at + 16 + length]
            at += 16 + length
            if len(frame) < length:
                break   # still being written
            kind = {b"\x08\x06": "arp"}.get(frame[12:14], "other")
            if frame[12:14] == b"\x08\x00":
                kind = {6: "tcp", 17: "udp"}.get(frame[23], "other")
            found.append((kind, length))
        return found
