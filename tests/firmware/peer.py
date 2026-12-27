"""A TCP peer for the FreeRTOS PAL's tests (firmware/test_pal.c), which
reach it through QEMU's user network at 10.0.2.2. Each connection that
sends "hello" gets "abc" and is closed; any other is read to its end.
Each connection's bytes and end go to the journal as peer.connection:
"eof" for FIN, "reset" for RST.
"""

from __future__ import annotations

import socket
import threading

from tiny_test_harness.journal import Journal


class Peer:
    def __init__(self, journal: Journal, *, name: str = "peer"):
        self.journal, self.name = journal, name
        self._listener = socket.create_server(("127.0.0.1", 0))
        self._listener.settimeout(0.1)
        self.port = self._listener.getsockname()[1]
        self._stopped = threading.Event()
        self._threads: list[threading.Thread] = []
        self._accept = threading.Thread(target=self._serve, name=f"{name}-accept")
        self._accept.start()

    def __enter__(self) -> Peer:
        return self

    def __exit__(self, *_: object) -> None:
        self._stopped.set()
        self._accept.join()
        for t in self._threads:
            t.join()
        self._listener.close()

    def _serve(self) -> None:
        while not self._stopped.is_set():
            try:
                conn, _ = self._listener.accept()
            except TimeoutError:
                continue
            t = threading.Thread(target=self._talk, args=(conn,), name=f"{self.name}-conn")
            t.start()
            self._threads.append(t)

    def _talk(self, conn: socket.socket) -> None:
        received, end = b"", "eof"
        conn.settimeout(0.1)
        with conn:
            while not self._stopped.is_set():
                try:
                    data = conn.recv(256)
                except TimeoutError:
                    continue
                except ConnectionResetError:
                    end = "reset"
                    break
                if not data:
                    break
                received += data
                if received == b"hello":
                    conn.sendall(b"abc")
                    end = "closed by the peer"
                    break
            else:
                end = "open at the end"
        self.journal.append("message", "peer.connection", channel=self.name, direction="inbound",
                            attributes={"received": received.decode(errors="replace"), "end": end})  # fmt: skip

    def connections(self) -> list[dict]:
        return [r.attributes for r in self.journal.records()
                if r.test_id == self.journal.test_id and r.channel == self.name and r.type == "peer.connection"]
