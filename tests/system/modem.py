"""A simulated modem on a pseudo-terminal, for the example driver of
iotc-ref --modem (api-design.md, section 49.8). It answers and tells as
Quectel's BG95 manual says, and a test tells it what happens. It carries no
data. What real modems do otherwise, it can't show."""

from __future__ import annotations

import os
import select
import threading
import time
import tty
from pathlib import Path


class Modem:
    def __init__(self, path: Path):
        self.path = path            # a link to its port, which changes as it goes and comes
        self.answers_in_s = 0.05    # the manual allows most commands 300 ms
        self._lock = threading.RLock()
        self._ends = threading.Event()
        self._thread = threading.Thread(target=self._run, name="modem", daemon=True)
        self._port = self._other = -1
        self._last_command = 0.0
        self._begin()

    def _begin(self) -> None:
        self._stat, self._cause, self._cell = 2, 0, 0
        self._data = self._no_network = self._tells = False

    def __enter__(self) -> Modem:
        self.appear()
        self._thread.start()
        return self

    def __exit__(self, *_exc) -> None:
        self._ends.set()
        self._thread.join()
        if self._port >= 0:
            self.vanish()

    # --- What happens ---

    def register(self, cell: int = 0x0100) -> None:
        with self._lock:
            self._stat, self._no_network, self._cell = 1, False, cell
            self._tell(f'+CEREG: 1,"1A2B","{cell:08X}",8')

    def open_data(self) -> None:
        with self._lock:
            self._data = True
            self._tell("+CGEV: PDN ACT 1")

    def end_data(self) -> None:
        with self._lock:
            self._data = False
            self._tell("+CGEV: PDN DEACT 1")

    def lose(self, *, no_network: bool = False, refused: int = 0) -> None:
        """The registration, and the data connection with it."""
        with self._lock:
            self._stat, self._cause = (3, refused) if refused else (2, 0)
            self._no_network, self._data = no_network, False
            self._tell("+CGEV: NW DETACH")
            self._tell(f"+CEREG: {self._stat}")

    def restart(self) -> None:
        """A crash, or an order: it says when it is ready."""
        with self._lock:
            self._begin()
            self._say("RDY")

    def vanish(self) -> None:
        with self._lock:
            self.path.unlink()
            os.close(self._port)
            os.close(self._other)
            self._port = self._other = -1

    def appear(self) -> None:
        with self._lock:
            self._begin()
            self._port, self._other = os.openpty()
            tty.setraw(self._other)
            self.path.symlink_to(os.ttyname(self._other))

    def settle(self, quiet_s: float = 1.5, timeout: float = 30) -> None:
        """Waits until the driver has asked what it wants to know."""
        until = time.monotonic() + timeout
        begun = time.monotonic()
        while time.monotonic() - max(self._last_command, begun) < quiet_s:
            assert time.monotonic() < until, "the driver asks without an end"
            time.sleep(0.05)
        assert self._last_command > 0, "the driver has asked nothing"

    # --- The line ---

    def _say(self, *lines: str) -> None:
        if self._port >= 0:
            os.write(self._port, "".join(f"\r\n{line}\r\n" for line in lines).encode())

    def _tell(self, line: str) -> None:
        if self._tells:             # only once it has been asked to
            self._say(line)

    def _answer(self, command: str) -> list[str]:
        here = self._stat == 1
        cell = f'"1A2B","{self._cell:08X}",8'
        match command:
            case "ATE0" | "AT+CEREG=2" | "AT+CGREG=2":
                return []
            case "AT+CGEREP=2":
                self._tells = True
                return []
            case "AT+CEREG?" if self._stat == 3:
                return [f"+CEREG: 2,3,{cell},0,{self._cause}"]
            case "AT+CEREG?":
                return [f"+CEREG: 2,1,{cell}" if here else f"+CEREG: 2,{self._stat}"]
            case "AT+CGREG?":
                return ["+CGREG: 2,0"]
            case "AT+QNWINFO":
                return ['+QNWINFO: "eMTC","24405","LTE BAND 20",6400' if here else "+QNWINFO: No Service"]
            case "AT+CGACT?":
                return [f"+CGACT: 1,{int(self._data)}"]
            case "AT+CGPADDR=1":
                return [f"+CGPADDR: 1,{'10.76.51.180' if self._data else '0.0.0.0'}"]
            case "AT+QCSQ":
                return ['+QCSQ: "NOSERVICE"' if self._no_network or self._stat == 2 else '+QCSQ: "eMTC",-52,-81,195,-10']
        raise AssertionError(f"a command that the driver doesn't have: {command!r}")

    def _run(self) -> None:
        heard = b""
        while not self._ends.is_set():
            with self._lock:
                port = self._port
                ready = port >= 0 and bool(select.select([port], [], [], 0)[0])
                if ready:
                    heard += os.read(port, 256)
            if not ready:
                heard = heard if port >= 0 else b""
                self._ends.wait(0.01)
            while b"\r" in heard:
                command, _, heard = heard.partition(b"\r")
                self._last_command = time.monotonic()
                self._ends.wait(self.answers_in_s)
                with self._lock:
                    try:
                        self._say(*self._answer(command.decode()), "OK")
                    except AssertionError as e:
                        self._say(f"ERROR {e}")
                        raise
