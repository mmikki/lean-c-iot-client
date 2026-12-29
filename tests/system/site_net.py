"""A site behind one Linux device, for test_relay.py: three network
namespaces and the files of app/site as an integrator uses them
(docs/relay-guide.md).

    devices --lan-- the site's Linux device --wan-- the tunnel's end -- broker
    10.7.0.10       10.7.0.1   192.0.2.2          192.0.2.1
                    10.9.0.2 ===== WireGuard ===== 10.9.0.1

They are in a user namespace of their own, so the container needs no more
rights than for the other tests; the machine's kernel needs WireGuard and
nftables. The broker stays where the other tests have it. Two more HAProxies
bring it to 127.0.0.1:8883 at the tunnel's end, over a Unix socket, as a
socket's file is the same in every network namespace.
"""

from __future__ import annotations

import subprocess
import sys
import time
from pathlib import Path

FILES = Path(__file__).parents[2] / "app/site"
RELAY, OUTSIDE, INSIDE = "10.7.0.1", "192.0.2.1", "10.9.0.1"
HOST = "broker.test"  # the broker's name in its certificate (conftest.py)
PORT = 8883
# From one network namespace to another, with everything through.
BRIDGE = "defaults\n mode tcp\n timeout connect 5s\n timeout client 1h\n timeout server 1h\nlisten b\n bind {}\n server s {}\n"

# Counts the TCP packets that come to the cloud's end beside the tunnel.
SEEN = """table inet seen {
    counter beside { }
    chain arriving {
        type filter hook input priority filter;
        iifname "wan" meta l4proto tcp counter name beside
    }
}"""


class Site:
    def __init__(self, broker_port: int, workdir: Path):
        self.broker_port, self.workdir = broker_port, workdir
        self.pids: dict[str, int] = {}
        self.running: list[subprocess.Popen] = []

    def inside(self, where: str, *command: str | Path) -> list[str]:
        """The command, to run at the "site"'s Linux device, as a "device" on
        its network, or at the "cloud"'s end of the tunnel."""
        return ["nsenter", "-t", str(self.pids[where]), "-U", "-n", "--preserve-credentials", *map(str, command)]

    def run(self, where: str, command: str, check: bool = True) -> subprocess.CompletedProcess:
        done = subprocess.run(self.inside(where, "sh", "-c", command), capture_output=True, text=True, timeout=20)
        assert not check or done.returncode == 0, f"{where}: {command}: {done.stderr}"
        return done

    def _keep(self, command: list[str]) -> subprocess.Popen:
        with (self.workdir / "site.log").open("a") as log:
            process = subprocess.Popen(command, stdout=log, stderr=log)
        self.running.append(process)
        return process

    def _namespaces(self) -> None:
        self.pids["cloud"] = self._keep(["unshare", "-Urn", "sleep", "infinity"]).pid
        self._wait(lambda: self._ready("cloud"))
        for where in ("site", "device"):
            self.pids[where] = self._keep(self.inside("cloud", "unshare", "-n", "sleep", "infinity")).pid
            self._wait(lambda where=where: self._ready(where))
        lan, wan = self.pids["device"], self.pids["cloud"]
        self.run("site", f"""set -e
            ip link add lan type veth peer name eth0 netns {lan}
            ip link add wan type veth peer name wan netns {wan}
            ip addr add {RELAY}/24 dev lan; ip addr add 192.0.2.2/24 dev wan
            ip link set lo up; ip link set lan up; ip link set wan up""")
        self.run("device", f"ip addr add 10.7.0.10/24 dev eth0; ip link set lo up; ip link set eth0 up; ip route add default via {RELAY}")
        self.run("cloud", f"ip addr add {OUTSIDE}/24 dev wan; ip link set lo up; ip link set wan up")

    def _ready(self, where: str) -> bool:
        """Whether unshare has become sleep. The namespace is there a moment
        earlier, but without its user map nothing in it has any rights."""
        return Path(f"/proc/{self.pids[where]}/comm").read_text() == "sleep\n"

    @staticmethod
    def _wait(ready, timeout: float = 10) -> None:
        end = time.monotonic() + timeout
        while not ready():
            assert time.monotonic() < end, "the site didn't start: see site.log"
            time.sleep(0.02)

    def _tunnel(self) -> None:
        """wg-quick on the guide's files, with keys made here."""
        keys = {}
        for who in ("SITE", "CLOUD"):
            private = subprocess.run(["wg", "genkey"], capture_output=True, text=True, check=True).stdout.strip()
            public = subprocess.run(["wg", "pubkey"], input=private, capture_output=True, text=True, check=True)
            keys |= {f"{who}_PRIVATE_KEY": private, f"{who}_PUBLIC_KEY": public.stdout.strip()}
        for where in ("cloud", "site"):
            text = (FILES / f"wg-{where}.conf").read_text()
            for name, key in keys.items():
                text = text.replace(name, key)
            path = Path(f"/etc/wireguard/wg-{where}.conf")
            path.parent.mkdir(exist_ok=True)
            path.touch(mode=0o600)
            path.write_text(text)
            self.run(where, f"wg-quick up wg-{where}")

    def _haproxy(self, where: str | None, config: Path) -> subprocess.Popen:
        command = ["haproxy", "-db", "-f", str(config)]
        return self._keep(self.inside(where, *command) if where else command)

    def listens(self, where: str, address: str) -> bool:
        return address in self.run(where, "ss -Hltn").stdout

    def start_relay(self) -> None:
        self.relay = self._haproxy("site", FILES / "haproxy-site.cfg")
        self._wait(lambda: self.listens("site", f"{RELAY}:{PORT}"))

    def stop_relay(self) -> None:
        self.relay.kill()
        self.relay.wait()

    def link(self, state: str) -> None:
        """The modem's link: "down", without a word to anybody, or "up"."""
        self.run("cloud", f"ip link set wan {state}")

    def reaches(self, where: str, address: str, port: int) -> bool:
        """Whether a TCP connection from there gets an answer."""
        return self.run(where, f"timeout 1 bash -c 'exec 3<>/dev/tcp/{address}/{port}'", check=False).returncode == 0

    def tcp_outside(self) -> int:
        """The TCP packets that came to the cloud's end beside the tunnel."""
        return int(self.run("cloud", "nft list counter inet seen beside | sed -n 's/.*packets \\([0-9]*\\).*/\\1/p'").stdout)

    def __enter__(self) -> Site:
        try:
            self._namespaces()
            self._tunnel()
            self.run("cloud", f"nft '{SEEN}'")
            self.run("site", f"nft -f {FILES / 'nftables-site.conf'}")
            socket = self.workdir / "broker.sock"
            for n, (where, bind, to) in enumerate(((None, f"unix@{socket}", f"127.0.0.1:{self.broker_port}"),
                                                   ("cloud", f"127.0.0.1:{PORT}", f"unix@{socket}"))):  # fmt: skip
                config = self.workdir / f"bridge-{n}.cfg"
                config.write_text(BRIDGE.format(bind, to))
                self._haproxy(where, config)
                self._wait(socket.exists)
            self._haproxy("cloud", FILES / "haproxy-cloud.cfg")
            names = self.workdir / "dnsmasq.conf"
            names.write_text((FILES / "dnsmasq-site.conf").read_text().replace("broker.example.com", HOST))
            # --no-daemon: it stays root, as a user namespace has no other user to change to.
            self._keep(self.inside("site", "dnsmasq", "--no-daemon", f"--conf-file={names}"))
            self.start_relay()
            self._wait(lambda: self.listens("cloud", f"{INSIDE}:{PORT}") and self.listens("site", f"{RELAY}:53"))
        except BaseException:
            print((self.workdir / "site.log").read_text(), file=sys.stderr)
            self.__exit__()
            raise
        return self

    def __exit__(self, *_) -> None:
        for process in reversed(self.running):   # the namespaces last, and what is in them ends with them
            process.kill()
            process.wait()
