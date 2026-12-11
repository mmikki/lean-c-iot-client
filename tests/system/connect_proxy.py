"""An HTTP CONNECT proxy for one test (CONN-8): it opens a tunnel to the
host and port a client asks for, and relays both ways until either side
closes. It resolves names itself, from its own table, as a proxy in front
of a network without DNS would.

Each request is recorded in the journal as proxy.request, with its target,
whether it carried credentials and the status of the reply. The
credentials themselves aren't recorded: a test registers them as a
journal secret.

    with ConnectProxy(journal, {"broker.test": "127.0.0.1"}) as proxy:
        device.start("--proxy", f"127.0.0.1:{proxy.port}")
"""

from __future__ import annotations

import base64
import socket
import threading

from tiny_test_harness.journal import Journal

REASONS = {200: "Connection established", 403: "Forbidden", 407: "Proxy Authentication Required"}


class ConnectProxy:
    def __init__(
        self,
        journal: Journal,
        names: dict[str, str] | None = None,
        *,
        credentials: str | None = None,
        refuse: int | None = None,
        name: str = "proxy",
    ):
        """credentials: the "user:password" it requires. refuse: a status it
        answers every request with, such as 403."""
        self.journal, self.name = journal, name
        self.names = {host.lower(): address for host, address in (names or {}).items()}
        self.credentials, self.refuse = credentials, refuse
        self._server = socket.create_server(("127.0.0.1", 0))
        self._server.settimeout(0.1)
        self.port = self._server.getsockname()[1]
        self._stopped = threading.Event()
        self._sockets: list[socket.socket] = []
        self._threads: list[threading.Thread] = []
        self._accept = threading.Thread(target=self._serve, name=f"{name}-accept")
        self._accept.start()
        self._since = journal.append("lifecycle", "proxy.listening", channel=name, attributes={"port": self.port}).seq

    def __enter__(self) -> ConnectProxy:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    def close(self) -> None:
        self._stopped.set()
        self._accept.join()
        for s in list(self._sockets):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            s.close()
        for t in self._threads:
            t.join(timeout=2)
        self._server.close()

    def requests(self) -> list[dict]:
        """This proxy's requests: a journal can hold earlier tests'."""
        return [r.attributes for r in self.journal.records(self._since) if r.channel == self.name and r.type == "proxy.request"]

    def _serve(self) -> None:
        while not self._stopped.is_set():
            try:
                client, _ = self._server.accept()
            except TimeoutError:
                continue
            except OSError:
                return
            self._sockets.append(client)
            self._start(self._handle, client)

    def _start(self, target, *args) -> None:
        thread = threading.Thread(target=target, args=args, name=f"{self.name}-conn", daemon=True)
        self._threads.append(thread)
        thread.start()

    def _handle(self, client: socket.socket) -> None:
        header = b""
        client.settimeout(5)
        try:
            while b"\r\n\r\n" not in header and len(header) < 8192:
                chunk = client.recv(4096)
                if not chunk:
                    return
                header += chunk
        except OSError:
            return
        head, _, early = header.partition(b"\r\n\r\n")
        lines = head.decode("latin-1").split("\r\n")
        method, target, _ = (lines[0].split(" ") + ["", "", ""])[:3]
        fields = {k.strip().lower(): v.strip() for k, _, v in (line.partition(":") for line in lines[1:])}
        auth = fields.get("proxy-authorization", "")
        expected = "Basic " + base64.b64encode(self.credentials.encode()).decode() if self.credentials else None
        status = 200
        if method != "CONNECT" or early:
            status = 400
        elif self.refuse is not None:
            status = self.refuse
        elif expected is not None and auth != expected:
            status = 407
        upstream = None
        if status == 200:
            host, _, port = target.rpartition(":")
            host = host.strip("[]")
            try:
                upstream = socket.create_connection((self.names.get(host.lower(), host), int(port)), timeout=5)
            except (OSError, ValueError):
                status = 502
        self.journal.append(
            "message", "proxy.request", channel=self.name, direction="inbound",
            attributes={"method": method, "target": target, "host": fields.get("host", ""),
                        "with_credentials": bool(auth), "status": status},
        )  # fmt: skip
        reply = f"HTTP/1.1 {status} {REASONS.get(status, 'Error')}\r\n"
        if status == 407:
            reply += 'Proxy-Authenticate: Basic realm="test"\r\n'
        try:
            client.sendall((reply + "\r\n").encode())
        except OSError:
            return
        if upstream is None:
            client.close()
            return
        self._sockets.append(upstream)
        client.settimeout(None)
        self._start(self._relay, upstream, client)
        self._relay(client, upstream)

    @staticmethod
    def _relay(source: socket.socket, sink: socket.socket) -> None:
        try:
            while data := source.recv(65536):
                sink.sendall(data)
        except OSError:
            pass
        for s in (source, sink):
            try:
                s.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
