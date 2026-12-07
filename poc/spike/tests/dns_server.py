"""A small DNS server over UDP for the tests, which journals every query.

It answers A queries for the names it is given, and for any name can instead
answer NXDOMAIN, or nothing at all, or answer late. Other query types get an
empty answer. Enough for a client that looks up IPv4 addresses (EVT-5); a
candidate for tiny-test-harness.

    with DnsServer(journal, {"broker.test": "127.0.0.1"}) as dns:
        dns.behave("broker.test", "drop")        # or "nxdomain", or "answer"
        dns.delay = 0.5
        dns.ttl = 0                              # seconds; 60 by default
"""

from __future__ import annotations

import socket
import struct
import threading
import time

TYPES = {1: "A", 28: "AAAA"}


def _parse_question(packet: bytes) -> tuple[int, str, int, bytes]:
    """The ID, the name, the type, and the question's bytes as sent."""
    query_id = struct.unpack("!H", packet[:2])[0]
    labels, i = [], 12
    while packet[i] != 0:
        labels.append(packet[i + 1:i + 1 + packet[i]].decode("ascii"))
        i += 1 + packet[i]
    qtype = struct.unpack("!H", packet[i + 1:i + 3])[0]
    return query_id, ".".join(labels), qtype, packet[12:i + 5]


class DnsServer:
    def __init__(self, journal, records: dict[str, str], name: str = "dns"):
        self.journal = journal
        self.name = name
        self.records = {k.lower(): v for k, v in records.items()}
        self.behaviour: dict[str, str] = {}
        self.delay = 0.0
        self.ttl = 60
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._socket.bind(("127.0.0.1", 0))
        self._socket.settimeout(0.1)
        self.port = self._socket.getsockname()[1]
        self._stopped = False
        self._thread = threading.Thread(target=self._serve, name=f"{name}-serve")

    @property
    def address(self) -> str:
        return f"127.0.0.1:{self.port}"

    def behave(self, name: str, how: str) -> None:
        """For `name`: "answer" (the default), "nxdomain" or "drop"."""
        self.behaviour[name.lower()] = how

    def queries(self, name: str | None = None) -> list:
        return [r for r in self.journal.records(after=self._started) if r.channel == self.name
                and r.type == "dns.query" and (name is None or r.attributes["name"] == name.lower())]

    def __enter__(self) -> DnsServer:
        self._started = self.journal.last_seq
        self.journal.append("lifecycle", "dns.listening", channel=self.name,
                            attributes={"port": self.port, "records": self.records})
        self._thread.start()
        return self

    def __exit__(self, *_: object) -> None:
        self._stopped = True
        self._thread.join()
        self._socket.close()

    def _serve(self) -> None:
        while not self._stopped:
            try:
                packet, peer = self._socket.recvfrom(512)
            except TimeoutError:
                continue
            try:
                query_id, name, qtype, question = _parse_question(packet)
            except (IndexError, struct.error, UnicodeDecodeError):
                continue
            name = name.lower()
            how = self.behaviour.get(name, "answer")
            self.journal.append("message", "dns.query", channel=self.name, direction="inbound",
                                attributes={"name": name, "type": TYPES.get(qtype, qtype),
                                            "id": query_id, "behaviour": how})
            if how == "drop":
                continue
            if self.delay:
                time.sleep(self.delay)
            self._answer(peer, query_id, name, qtype, question, how)

    def _answer(self, peer, query_id: int, name: str, qtype: int, question: bytes, how: str) -> None:
        address = self.records.get(name)
        if how == "nxdomain" or address is None:
            rcode, answers = 3, b""
        elif qtype == 1:
            rcode = 0
            answers = struct.pack("!HHHIH", 0xC00C, 1, 1, self.ttl, 4) + socket.inet_aton(address)
        else:
            rcode, answers = 0, b""
        count = 1 if answers else 0
        header = struct.pack("!HHHHHH", query_id, 0x8180 | rcode, 1, count, 0, 0)
        self._socket.sendto(header + question + answers, peer)
        self.journal.append("message", "dns.answer", channel=self.name, direction="outbound",
                            attributes={"name": name, "rcode": rcode, "ttl": self.ttl,
                                        "address": address if count else None})
