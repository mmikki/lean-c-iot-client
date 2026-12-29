"""A site whose devices reach the cloud through one Linux device: a relay in
an outer tunnel, with the files of app/site as docs/relay-guide.md has them
(site_net.py). The broker meets each device itself, from end to end."""

from __future__ import annotations

import json
import re
import time

import pytest
from conftest import COMMAND, REPLY, TELEMETRY, Device, ping, pong
from site_net import FILES, HOST, INSIDE, OUTSIDE, PORT, RELAY, Site
from tiny_test_harness import DutProcess
from tiny_test_harness.pkcs11 import SoftToken


@pytest.fixture
def site(broker, tmp_path) -> Site:
    with Site(broker.port, tmp_path) as site:
        yield site


@pytest.fixture
def at_site(site, device) -> Device:
    """The device on the site's network, which finds the broker by the name
    in its certificate at the site's name server."""
    options = list(device.options)
    for name, value in (("--host", HOST), ("--port", str(PORT))):
        options[options.index(name) + 1] = value
    device.options = [*site.inside("device", device.binary)[1:], *options, "--dns-server", f"{RELAY}:53"]
    device.binary = "nsenter"
    return device


@pytest.fixture
def others(at_site, journal, tmp_path, manufacturer):
    """More devices at the site: others(n) gives n, SN-0002 and so on."""
    made = []

    def make(n: int) -> list[DutProcess]:
        for i in range(2, 2 + n):
            token = SoftToken(journal, tmp_path / f"token-{i}")
            token.provision_idevid(manufacturer.idevid_ca, f"SN-{i:04}")
            options = list(at_site.options)
            for name, value in (("--module", token.module), ("--token", token.label), ("--pin-file", str(token.pin_file))):
                options[options.index(name) + 1] = str(value)
            made.append(DutProcess(journal, ["nsenter", *options], name=f"device-{i}", env=token.env))
        return made

    yield make
    for process in made:
        process.close()


def seqs(cloud) -> list[int]:
    """The numbers of the readings that have reached the cloud."""
    journal = cloud.journal
    return [json.loads(r.body)["seq"] for r in journal.records()
            if r.test_id == journal.test_id and r.channel == "cloud" and r.type == "mqtt.publish"
            and r.attributes["topic"] == TELEMETRY]  # fmt: skip


def test_a_device_works_through_the_relay_and_only_the_tunnel_is_seen_outside(site, at_site, cloud):
    at_site.start("--publish-every", 200)

    at_site.wait_connected()
    # The broker's rules let only SN-0001 publish this: it has met the device
    # itself, by its certificate, and not the relay.
    assert cloud.wait_for_publish(TELEMETRY).json() == {"seq": 0}
    at_site.wait_for_log("app.subscribed", filter=COMMAND)
    cloud.publish(COMMAND, ping(1), qos=1)
    pong(cloud.wait_for_publish(REPLY), 1)
    assert site.tcp_outside() == 0


def test_the_devices_port_isnt_on_the_internet_and_the_site_routes_nothing(site):
    assert site.reaches("device", RELAY, PORT)
    assert site.reaches("site", INSIDE, PORT)
    # Outside the tunnel, nothing listens.
    assert not site.reaches("site", OUTSIDE, PORT)
    # A device comes no further than the relay.
    for address in (OUTSIDE, INSIDE):
        assert not site.reaches("device", address, PORT)
    # What else runs on the Linux device is closed to the devices, and to the tunnel.
    site._keep(site.inside("site", "python3", "-m", "http.server", "2222", "--bind", "0.0.0.0"))
    site._wait(lambda: site.listens("site", "0.0.0.0:2222"))
    assert site.reaches("site", RELAY, 2222)
    assert not site.reaches("device", RELAY, 2222)
    assert not site.reaches("cloud", "10.9.0.2", 2222)
    assert not site.reaches("cloud", "192.0.2.2", 2222)


def test_every_device_connects_again_after_the_relay_restarts(site, at_site, others, cloud):
    devices = [at_site, *others(3)]
    for device in devices:
        device.start()
    for device in devices:
        device.wait_for_log("conn.state", state="connected", timeout=10)

    site.stop_relay()
    for device in devices:
        device.wait_for_log("conn.state", state="backoff", timeout=10)
    site.start_relay()
    for device in devices:
        device.wait_for_log("conn.state", state="connected", timeout=10)


def test_a_short_cut_keeps_the_connection_and_what_the_client_holds(site, at_site, cloud):
    """What the guide says of an outage: the client keeps a few messages and
    refuses the rest. The connection is the same one afterwards."""
    at_site.start("--publish-every", 500)
    at_site.wait_connected()
    cloud.wait_for_publish(TELEMETRY)

    site.link("down")
    at_site.wait_for_log("app.not_published", why="IOTC_E_FULL", timeout=15)
    kept = max(seqs(cloud))
    site.link("up")
    deadline = time.monotonic() + 15
    while max(seqs(cloud)) < kept + 8 and time.monotonic() < deadline:
        time.sleep(0.1)
    after = [s for s in seqs(cloud) if s > kept]
    assert after[0] == kept + 1, after          # the first that waited arrives,
    assert after != list(range(after[0], after[-1] + 1))   # and some were lost
    connected = [e for e in at_site.log_events("conn.state") if e.fields.get("state") == "connected"]
    assert len(connected) == 1


def test_one_faulty_device_cant_take_the_others_places(site, at_site):
    """A device that opens connection after connection has at most 4."""
    script = f"""
import socket, time
s = []
for _ in range(20):
    try: c = socket.create_connection(("{RELAY}", {PORT}), 2); c.settimeout(0.2); s.append(c)
    except ConnectionError: pass
time.sleep(1); alive = 0
for c in s:
    try: alive += c.recv(1) != b""
    except TimeoutError: alive += 1
    except OSError: pass
print(alive)"""
    assert int(site.run("device", f"python3 -c '{script}'").stdout) == 4


def test_the_relays_idle_time_fits_the_longest_keep_alive():
    """AWS IoT Core and the client allow 1,200 s, and a server waits 1.5 times that."""
    for name in ("haproxy-site.cfg", "haproxy-cloud.cfg"):
        times = re.findall(r"timeout (client|server) (\d+)m", (FILES / name).read_text())
        assert len(times) == 2 and all(int(minutes) * 60 > 1.5 * 1200 for _, minutes in times), name
