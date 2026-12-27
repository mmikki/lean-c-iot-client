"""A DNS server for one test: it answers A queries for the names it knows,
and every other query with no answer. It records each query in the
journal as dns.query, so a test can see what the device asked.

It is enough for a client's lookup (EVT-5, D-13): one question per query,
over UDP, no recursion, no EDNS in the answer.
"""

from __future__ import annotations

import socket
import struct
import threading

from tiny_test_harness.journal import Journal

TYPE_A, TYPE_AAAA, CLASS_IN = 1, 28, 1
NAMES = {TYPE_A: "A", TYPE_AAAA: "AAAA"}


def _read_name(data: bytes, pos: int) -> tuple[str, int]:
    labels = []
    while data[pos]:
        n = data[pos]
        labels.append(data[pos + 1 : pos + 1 + n].decode("ascii"))
        pos += 1 + n
    return ".".join(labels), pos + 1


class DnsServer:
    def __init__(self, journal: Journal, records: dict[str, str], *, name: str = "dns", port: int = 0):
        self.journal, self.name = journal, name
        self.records = {host.lower(): socket.inet_aton(address) for host, address in records.items()}
        self._sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self._sock.bind(("127.0.0.1", port))  # 0: any; 53 for QEMU, whose guests ask there
        self._sock.settimeout(0.1)
        self.port = self._sock.getsockname()[1]
        self._stopped = threading.Event()
        self._thread = threading.Thread(target=self._serve, name=f"{name}-serve")
        self._thread.start()
        journal.append("lifecycle", "dns.listening", channel=name, attributes={"port": self.port})

    def __enter__(self) -> DnsServer:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def close(self) -> None:
        self._stopped.set()
        self._thread.join()
        self._sock.close()

    def _serve(self) -> None:
        while not self._stopped.is_set():
            try:
                query, peer = self._sock.recvfrom(512)
            except TimeoutError:
                continue
            try:
                answer = self._answer(query)
            except (IndexError, UnicodeDecodeError, struct.error):
                continue  # not a query this server understands
            self._sock.sendto(answer, peer)

    def _answer(self, query: bytes) -> bytes:
        ident, _flags, qdcount = struct.unpack("!HHH", query[:6])
        if qdcount != 1:
            raise IndexError
        host, end = _read_name(query, 12)
        qtype, qclass = struct.unpack("!HH", query[end : end + 4])
        question = query[12 : end + 4]
        address = self.records.get(host.lower()) if qtype == TYPE_A and qclass == CLASS_IN else None
        self.journal.append(
            "message", "dns.query", channel=self.name, direction="inbound",
            attributes={"host": host, "type": NAMES.get(qtype, qtype), "answered": address is not None},
        )  # fmt: skip
        # A response, authoritative, recursion available; NOERROR, or
        # NXDOMAIN for a name the server doesn't know at all.
        rcode = 0 if host.lower() in self.records else 3
        header = struct.pack("!HHHHHH", ident, 0x8580 | rcode, 1, 1 if address else 0, 0, 0)
        out = header + question
        if address:
            out += b"\xc0\x0c" + struct.pack("!HHIH", TYPE_A, CLASS_IN, 60, 4) + address
        return out

    def queries(self) -> list[dict]:
        return [r.attributes for r in self.journal.records()
                if r.test_id == self.journal.test_id and r.channel == self.name and r.type == "dns.query"]
