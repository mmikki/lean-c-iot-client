"""An EMQX broker for one test (api-design.md, section 27), beside
tiny-test-harness's Mosquitto and with what the tests use of it: start(),
stop(), restart(), the port, and the server's log into the journal, line by
line as `log.text` on the broker's channel.

One TLS listener requires a client certificate from `cafile`, and takes its
common name as the user name (`peer_cert_as_username = cn`). `rules` are
the lines of EMQX's file authorization (acl.conf), such as
`{allow, all, publish, ["d2c/${username}/#"]}.`; a request no rule matches
is denied, and a denied publish is dropped, the connection kept.
set_rules() replaces them while the broker runs, and kick() ends a
client's connection, both through EMQX's command line (`emqx ctl`), as an
operator would (api-design.md, section 32).

EMQX runs from the release in the dev image (EMQX_HOME, /opt/emqx), with
its configuration, data and log in `workdir`: the start script takes its
root from BASE_RUNNER_ROOT_DIR. It boots only the broker with
authentication and authorization (EMQX_FEATURES=ESSENTIAL), without the
dashboard and the REST API, and with the `legacy` security profile set,
whose `hardened` successor refuses a client without an authenticator: the
client's certificate is all the identity the tests give.

    with Emqx(journal, workdir, certfile=..., keyfile=..., cafile=..., rules=[...]) as broker:
        broker.start()
"""

from __future__ import annotations

import os
import shutil
import socket
import subprocess
import threading
import time
from collections.abc import Sequence
from pathlib import Path
from typing import IO

from tiny_test_harness.channel import DEFAULT_TIMEOUT, Channel
from tiny_test_harness.journal import HarnessError, Journal, Record

EMQX_HOME = Path(os.environ.get("EMQX_HOME", "/opt/emqx"))
START_TIMEOUT = 60.0
STOP_TIMEOUT = 30.0
RUNNING = "is running now!"


def _free_port() -> int:
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Emqx(Channel):
    def __init__(
        self,
        journal: Journal,
        workdir: str | Path,
        *,
        certfile: str | Path,
        keyfile: str | Path,
        cafile: str | Path,
        rules: Sequence[str],
        name: str = "broker",
        port: int = 0,
    ):
        super().__init__(journal, name)
        if not (EMQX_HOME / "bin/emqx").exists():
            raise HarnessError(f"{name}: no EMQX at {EMQX_HOME}: rebuild the dev image, or set EMQX_HOME")
        self.workdir = Path(workdir)
        self.port = port or _free_port()
        etc = self.workdir / "etc"
        shutil.copytree(EMQX_HOME / "etc", etc, ignore=shutil.ignore_patterns("examples", "certs"))
        self.rules_file = etc / "acl.conf"
        self.rules_file.write_text("".join(f"{line}\n" for line in rules))
        (etc / "emqx.conf").write_text(f"""\
node {{
  name = "emqx@127.0.0.1"
  cookie = "lean-iotc-tests"
  data_dir = "{self.workdir / 'data'}"
}}
cluster {{
  name = lean_iotc_tests
  discovery_strategy = manual
}}
log.console {{
  enable = true
  level = info
}}
log.file.default.enable = false
listeners.tcp.default.enable = false
listeners.ws.default.enable = false
listeners.wss.default.enable = false
listeners.ssl.default {{
  bind = "127.0.0.1:{self.port}"
  ssl_options {{
    cacertfile = "{cafile}"
    certfile = "{certfile}"
    keyfile = "{keyfile}"
    verify = verify_peer
    fail_if_no_peer_cert = true
  }}
}}
mqtt.peer_cert_as_username = cn
authorization {{
  no_match = deny
  deny_action = ignore
  cache.enable = false
  sources = [{{type = file, enable = true, path = "{etc / 'acl.conf'}"}}]
}}
""")
        self.env = {
            **os.environ,
            "BASE_RUNNER_ROOT_DIR": str(self.workdir),
            "EMQX_LOG_DIR": str(self.workdir / "log"),
            "EMQX_FEATURES": "ESSENTIAL",
            "EMQX_SECURITY_PROFILE": "legacy",
        }
        self._process: subprocess.Popen | None = None
        self._reader: threading.Thread | None = None

    def __enter__(self) -> Emqx:
        return self

    def __exit__(self, *_: object) -> None:
        self.close()

    @property
    def running(self) -> bool:
        return self._process is not None and self._process.poll() is None

    def start(self, timeout: float = START_TIMEOUT) -> Record:
        """Start the broker, and return once it accepts connections."""
        if self.running:
            raise RuntimeError(f"{self.name} is already running")
        began = time.monotonic()
        started = self.journal.last_seq
        self._process = subprocess.Popen(
            [EMQX_HOME / "bin/emqx", "foreground"], env=self.env, cwd=self.workdir,
            stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        )  # fmt: skip
        self._reader = threading.Thread(target=self._read, args=(self._process.stdout,))
        self._reader.start()
        deadline = began + timeout
        while not (self._said(RUNNING, started) and self._accepts()):
            if self._process.poll() is not None or time.monotonic() > deadline:
                self._terminate()
                lines = [r.attributes["line"] for r in self.journal.records(started) if self._mine(r)][-15:]
                raise HarnessError(f"{self.name} did not start:\n  " + "\n  ".join(lines))
            time.sleep(0.05)
        return self.journal.append(
            "lifecycle", "broker.started", channel=self.name,
            attributes={"port": self.port, "start_ms": round((time.monotonic() - began) * 1000)},
        )  # fmt: skip

    def stop(self) -> Record:
        """Stop the broker cleanly. The request is recorded first; waiting
        happens outside the journal lock, as the broker's last log lines
        still need to be recorded."""
        process = self._process
        if process is None or process.poll() is not None:
            raise RuntimeError(f"{self.name} is not running")
        self.journal.append_after(
            process.terminate, "lifecycle", "broker.stop_requested", channel=self.name, direction="outbound",
        )  # fmt: skip
        self._terminate()
        return self.journal.append(
            "lifecycle", "broker.stopped", channel=self.name, attributes={"exit_code": process.returncode},
        )  # fmt: skip

    def restart(self) -> Record:
        self.stop()
        return self.start()

    def ctl(self, *args: str) -> str:
        """Run `emqx ctl` against the running broker, and return its output."""
        result = subprocess.run(
            [EMQX_HOME / "bin/emqx", "ctl", *args], env=self.env, cwd=self.workdir,
            capture_output=True, text=True, timeout=60,
        )  # fmt: skip
        output = (result.stdout + result.stderr).strip()
        self.journal.append(
            "message", "broker.ctl", channel=self.name, direction="outbound",
            attributes={"args": list(args), "output": output, "exit_code": result.returncode},
        )  # fmt: skip
        if result.returncode != 0:
            raise HarnessError(f"{self.name}: emqx ctl {' '.join(args)} failed: {output}")
        return output

    def set_rules(self, rules: Sequence[str]) -> None:
        """Replace the file authorization's rules on the running broker: it
        reads the file again when its source is loaded again, and applies
        them to the next request, on connections already up too."""
        self.rules_file.write_text("".join(f"{line}\n" for line in rules))
        source = self.workdir / "authz.hocon"
        source.write_text(f'authorization.sources = [{{type = file, enable = true, path = "{self.rules_file}"}}]\n')
        output = self.ctl("conf", "load", "--merge", str(source))
        if "load authorization on cluster ok" not in output:
            raise HarnessError(f"{self.name}: the rules weren't loaded: {output}")

    def kick(self, client_id: str) -> None:
        """End a client's connection, as an operator does."""
        self.ctl("clients", "kick", client_id)

    def wait_until_away(self, client_id: str, timeout: float = 30.0) -> None:
        """Return once EMQX has noticed that a client's connection is gone:
        its session is kept, and what is sent to it from now on is queued.
        EMQX logs nothing at this point, so its command line is asked."""
        deadline = time.monotonic() + timeout
        while "connected=false" not in (output := self.ctl("clients", "show", client_id)):
            if time.monotonic() > deadline:
                raise HarnessError(f"{self.name}: {client_id} is still connected after {timeout} s: {output}")
            time.sleep(0.05)

    def log_lines(self, containing: str = "") -> list[Record]:
        return [r for r in self.journal.records(self._start) if self._mine(r) and containing in r.attributes["line"]]

    def wait_for_log(self, containing: str, timeout: float = DEFAULT_TIMEOUT) -> Record:
        """Return the next broker log line that contains this text."""
        what = f"broker log line containing {containing!r}"
        record = self._next(
            "log", what, lambda r: r.type == "log.text" and containing in r.attributes["line"], timeout,
        )  # fmt: skip
        self._result(True, what, record)
        return record

    def close(self) -> None:
        if self.running:
            self.stop()

    def _mine(self, record: Record) -> bool:
        return record.channel == self.name and record.type == "log.text"

    def _said(self, text: str, after: int) -> bool:
        return any(self._mine(r) and text in r.attributes["line"] for r in self.journal.records(after))

    def _accepts(self) -> bool:
        try:
            socket.create_connection(("127.0.0.1", self.port), timeout=0.5).close()
            return True
        except OSError:
            return False

    def _terminate(self) -> None:
        process = self._process
        assert process is not None, "only called once the broker has started"
        if process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=STOP_TIMEOUT)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()
        if self._reader:
            self._reader.join()

    def _read(self, stream: IO[bytes]) -> None:
        try:
            for line in stream:
                self.journal.append(
                    "message", "log.text", channel=self.name, direction="inbound",
                    attributes={"line": line.decode(errors="replace").rstrip()},
                )  # fmt: skip
        except Exception as error:
            self.journal.fail(error)
