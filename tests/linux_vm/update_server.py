"""The server that updates come from (api-design.md, section 38): HTTPS with
ranges, as RAUC streams a bundle. It can also fail as servers and networks
do. The device trusts what is signed, not this server."""

from __future__ import annotations

import http.server
import re
import socket
import ssl
import threading
import time
from pathlib import Path


class UpdateServer:
    def __init__(self, files: Path, cert: Path, key: Path, port: int = 8443):
        self.stall_after: int | None = None  # bytes in all, then it sends no more
        self.sent = 0
        self.asked: list[str] = []
        self.stopped = threading.Event()
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"
            timeout = 60

            def setup(self) -> None:
                self.request.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                super().setup()

            def log_message(self, format, *args) -> None:
                pass

            def do_HEAD(self) -> None:
                self.do_GET()

            def do_GET(self) -> None:
                outer.asked.append(self.path)
                file = files / self.path.lstrip("/")
                if "/" in self.path[1:] or not file.is_file():
                    self.send_error(404)
                    return
                size = file.stat().st_size
                first, last = 0, size - 1
                part = re.fullmatch(r"bytes=(\d+)-(\d*)", self.headers.get("Range", ""))
                if part:
                    first, last = int(part[1]), min(int(part[2] or last), last)
                    self.send_response(206)
                    self.send_header("Content-Range", f"bytes {first}-{last}/{size}")
                else:
                    self.send_response(200)
                self.send_header("Accept-Ranges", "bytes")
                self.send_header("Content-Length", str(last - first + 1))
                self.end_headers()
                if self.command == "HEAD":
                    return
                with file.open("rb") as f:
                    f.seek(first)
                    left = last - first + 1
                    while left > 0:
                        if outer.stall_after is not None and outer.sent >= outer.stall_after:
                            outer.stopped.wait()
                            return
                        chunk = f.read(min(left, 65536))
                        self.wfile.write(chunk)
                        outer.sent += len(chunk)
                        left -= len(chunk)

        class Server(http.server.ThreadingHTTPServer):
            daemon_threads = True

            def handle_error(self, request, client_address) -> None:
                pass  # a device whose power is cut

        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(cert, key)
        self.server = Server(("0.0.0.0", port), Handler)
        self.server.socket = context.wrap_socket(self.server.socket, server_side=True, do_handshake_on_connect=False)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def wait_for(self, sent: int, timeout: float) -> None:
        end = time.monotonic() + timeout
        while self.sent < sent:
            assert time.monotonic() < end, f"{self.sent} bytes sent of {sent}; asked: {self.asked}"
            time.sleep(0.005)

    def close(self) -> None:
        self.stopped.set()
        self.server.shutdown()
        self.server.server_close()
