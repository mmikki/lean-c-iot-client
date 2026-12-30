"""The forwarding module (FWD-23; api-design.md, section 18.4, 8f): iotc-ref
with --forwarder, from the fwd preset's build, between a real Mosquitto as
the local broker and the system tests' broker as the cloud.

    sensor (MqttClient) -> local (Mosquitto) <-> forwarder (iotc-ref)
                                   -> link (TcpProxy) -> broker <- cloud

Run with IOTC_FWD=1 and IOTC_REF=build/fwd/iotc-ref, as scripts/check.sh's
system step does; other builds skip them.

The scenarios are PoC-3's (poc/forwarding/leg/test_leg.py): the templates
both ways, the QoS policy in a held cloud, a killed forwarder, a restarted
local broker, a flood, and refused rule sets, from the local file and from
the cloud, through the PoC's cloud in the reconciled model (the forwarder
has no other); and the logs, which hold no secrets (LOG-4).
"""

from __future__ import annotations

import getpass
import json
import os
import shutil
import sys
import tempfile
import threading
import time
from collections.abc import Iterator
from pathlib import Path

import pytest
from tiny_test_harness import ExpectationFailed
from tiny_test_harness.mqtt import Mosquitto, MqttClient
from tiny_test_harness.mqtt_codec import Packet

from check_api import payload_validator
from conftest import RECONCILING, ROOT, SERIAL, V311
from recon_bridge import Bridge

sys.path.insert(0, str(ROOT / "poc/config-reconciliation"))
import dcbor  # noqa: E402  the PoC's deterministic CBOR
from recon import EMPTY, h  # noqa: E402

pytestmark = pytest.mark.skipif(
    os.environ.get("IOTC_FWD") != "1" or V311, reason="the forwarder's build: IOTC_FWD=1, IOTC_REF=build/fwd/iotc-ref"
)

UP = f"d2c/{SERIAL}/fwd/"
DOWN = f"c2d/{SERIAL}/fwd/"
RULES = [
    {"name": "telemetry", "dir": "up", "from": "sensors/+/data", "to": "telemetry/{2}"},
    {"name": "stats", "dir": "up", "from": "stats/#", "to": "stats/{#}", "retain": True},
    {"name": "commands", "dir": "down", "from": "cmd/#", "to": "actuators/{#}"},
    {"name": "config", "dir": "down", "from": "cfg/#", "to": "config/{#}", "retain": True},
]
MAX_MESSAGE = 16384   # the forwarder's default: topic and payload
WINDOW = 16
NO_LIMIT = ("--publish-limit", "0,0")   # the forwarder wants a decision (FWD-36)


class LocalBroker(Mosquitto):
    """The local broker: the harness's Mosquitto, with a plain listener on
    127.0.0.1 and a Unix socket instead of TLS, anonymous clients, and the
    settings the integrator's guide recommends (FWD-34)."""

    def __init__(self, journal, workdir: Path):
        super().__init__(journal, workdir, certfile="-", keyfile="-", cafile="-", name="local")
        self.unix = workdir / "mqtt.sock"
        self.config_file.write_text("\n".join([
            f"user {getpass.getuser()}",       # else Mosquitto drops to its own, which can't bind the socket
            f"listener {self.port} 127.0.0.1",
            f"listener 0 {self.unix}",
            "allow_anonymous true",
            "persistence true",
            f"persistence_location {workdir}/",
            "autosave_on_changes true",
            "autosave_interval 1",
            "max_queued_messages 10000",
            "log_dest stdout",
            "log_type error",
            "log_type warning",
            "log_type notice",
            "log_type information",
            "log_timestamp false",
            "connection_messages true",
            "",
        ]))  # fmt: skip


@pytest.fixture
def local_broker(journal) -> Iterator[LocalBroker]:
    # A short directory: a Unix socket's path has at most 107 bytes.
    workdir = Path(tempfile.mkdtemp(prefix="local-", dir="/tmp"))
    try:
        with LocalBroker(journal, workdir) as broker:
            broker.start()
            yield broker
    finally:
        shutil.rmtree(workdir, ignore_errors=True)


@pytest.fixture
def sensor(journal, local_broker) -> Iterator[MqttClient]:
    """An application on the device's local broker: it publishes under
    cloud/out/ and reads cloud/in/."""
    with MqttClient(journal, "127.0.0.1", local_broker.port, name="sensor", subscribe=["cloud/in/#"]) as client:
        yield client


def local_file(tmp_path: Path, broker: str, rules: list | None = None, *, cloud_rules: bool = False,
               **members) -> Path:
    """cloud_rules: no fwd member, as with the registration module, where
    the cloud gives the rules (FWD-31, CFG-10)."""
    config = {
        "v": 1,
        "local": {"broker": broker, "session_expiry_s": 3600},
        "memory": {"window": WINDOW},
        **({} if cloud_rules else {"fwd": {"rules": RULES if rules is None else rules}}),
        **members,
    }
    path = tmp_path / "forwarder.json"
    path.write_text(json.dumps(config))
    return path


def wait_ready(device, timeout: float = 10) -> None:
    """Both legs up, in either order: the local one is often first. The
    cloud leg is ready once its subscription is acknowledged, a little after
    CONNACK: what the cloud publishes before is lost."""
    device.wait_connected(timeout)
    if not any(e.fields.get("local_state") == "ready" for e in device.log_events("fwd.local")):
        device.wait_for_log("fwd.local", local_state="ready", timeout=timeout)
    if not any(e.fields.get("filter") == DOWN + "#" for e in device.log_events("app.subscribed")):
        device.wait_for_log("app.subscribed", filter=DOWN + "#", timeout=timeout)


@pytest.fixture
def forwarder(device, tmp_path, local_broker, cloud):
    """The device as a forwarder on the local broker's Unix socket,
    connected both ways."""
    path = local_file(tmp_path, f"unix:{local_broker.unix}")
    device.start(*NO_LIMIT, "--forwarder", path)
    wait_ready(device)
    device.forwarder_file = path
    return device


def stats(device) -> dict:
    """The forwarder's counters, which iotc-ref logs as it stops: after the
    last PUBACKs, which may come after the message itself."""
    time.sleep(0.5)
    device.stop()
    return device.log_events("app.fwd_stats")[-1].fields


def receive(cloud: MqttClient, topic: str, n: int, timeout: float = 30) -> list[int]:
    """The seq of the next n messages on topic."""
    deadline = time.monotonic() + timeout
    return [cloud.wait_for_publish(topic, max(0.1, deadline - time.monotonic())).json()["seq"] for _ in range(n)]


# --- Templates --------------------------------------------------------------------------


def test_forwards_by_the_templates_both_ways(forwarder, sensor, cloud):
    device = forwarder
    sensor.publish("cloud/out/sensors/t1/data", {"t": 21.5}, qos=1)
    message = cloud.wait_for_publish(UP + "telemetry/t1")
    assert message.json() == {"t": 21.5} and message.qos == 1

    sensor.publish("cloud/out/sensors/t2/data", {"t": 3}, qos=0)
    assert cloud.wait_for_publish(UP + "telemetry/t2").qos == 0
    sensor.publish("cloud/out/stats/cpu/load", "0.5", qos=1)
    assert cloud.wait_for_publish(UP + "stats/cpu/load").payload == b"0.5"

    sensor.publish("cloud/out/other/thing", "no rule", qos=1)    # FWD-9: dropped, counted
    cloud.expect_no_publish(UP + "other/#", duration=1)

    cloud.publish(DOWN + "cmd/valve/1", "open", qos=1)
    message = sensor.wait_for_publish("cloud/in/actuators/valve/1")
    assert message.payload == b"open"

    counts = stats(device)
    assert counts["up_forwarded"] == 3 and counts["up_no_rule"] == 1
    assert counts["down_forwarded"] == 1
    assert counts["rule_set"] == "0"


def test_a_loopback_tcp_broker_works_too(device, tmp_path, local_broker, sensor, cloud):
    device.start(*NO_LIMIT, "--forwarder", local_file(tmp_path, f"127.0.0.1:{local_broker.port}"))
    wait_ready(device)
    sensor.publish("cloud/out/sensors/t1/data", {"seq": 1}, qos=1)
    assert receive(cloud, UP + "telemetry/t1", 1) == [1]


# --- The QoS policy and stalls ----------------------------------------------------------


def test_qos1_survives_a_held_cloud_and_qos0_drops_are_counted(forwarder, sensor, cloud, link):
    """FWD-15, FWD-16: QoS 1 waits in the local broker while the window is
    full; QoS 0 is dropped, and counted."""
    device = forwarder
    link.hold("both")
    for i in range(40):
        sensor.publish("cloud/out/sensors/q1/data", {"seq": i}, qos=1)
        sensor.publish("cloud/out/sensors/q0/data", {"seq": i}, qos=0)
    time.sleep(1)
    link.release()
    assert sorted(set(receive(cloud, UP + "telemetry/q1", 40))) == list(range(40))

    stall = device.wait_for_log("fwd.stall", cause="slots_full", timeout=10)
    assert stall.fields["ms"] >= 500
    counts = stats(device)
    assert counts["up_qos0_stall"] > 0
    assert counts["window_peak"] == WINDOW


def test_a_killed_forwarder_loses_no_qos1(forwarder, sensor, cloud, link):
    """FWD-14: the local PUBACK goes only after the cloud's, so what
    the forwarder held when it died comes again from the local broker. The
    cloud may get some twice (architecture 11.3)."""
    device = forwarder
    link.hold("both")
    for i in range(30):
        sensor.publish("cloud/out/sensors/k/data", {"seq": i}, qos=1)
    time.sleep(1)                       # the window is full, and held
    device.kill()
    link.drop_connections()             # what it had sent never reaches the cloud
    link.release()
    device.start(*NO_LIMIT, "--forwarder", device.forwarder_file)
    got: set[int] = set()
    deadline = time.monotonic() + 30
    while len(got) < 30 and time.monotonic() < deadline:
        got.add(cloud.wait_for_publish(UP + "telemetry/k", deadline - time.monotonic()).json()["seq"])
    assert got == set(range(30))


def test_a_flood_arrives_whole_and_in_order(forwarder, sensor, cloud):
    device = forwarder
    for i in range(300):
        sensor.publish("cloud/out/sensors/f/data", {"seq": i}, qos=1)
    assert receive(cloud, UP + "telemetry/f", 300) == list(range(300))
    counts = stats(device)
    assert counts["up_forwarded"] == 300 and counts["up_dropped"] == 0


def test_a_cloud_connection_dropped_in_a_flood_loses_nothing(forwarder, sensor, cloud, link):
    """FWD-14: the cloud connection drops with messages in the window; they
    go again after the reconnect, some perhaps twice, none lost."""
    for i in range(100):
        sensor.publish("cloud/out/sensors/d/data", {"seq": i}, qos=1)
    link.drop_connections()
    for i in range(100, 200):
        sensor.publish("cloud/out/sensors/d/data", {"seq": i}, qos=1)
    got: set[int] = set()
    deadline = time.monotonic() + 60
    while len(got) < 200 and time.monotonic() < deadline:
        got.add(cloud.wait_for_publish(UP + "telemetry/d", deadline - time.monotonic()).json()["seq"])
    assert got == set(range(200))


def test_two_sensors_at_once_each_arrive_in_order(forwarder, journal, local_broker, sensor, cloud):
    """The window is shared; each publisher's messages keep their order."""
    with MqttClient(journal, "127.0.0.1", local_broker.port, name="sensor2", subscribe=["none"]) as other:
        def flood(client: MqttClient, name: str) -> None:
            for i in range(150):
                client.publish(f"cloud/out/sensors/{name}/data", {"seq": i}, qos=1)

        threads = [threading.Thread(target=flood, args=(sensor, "a")), threading.Thread(target=flood, args=(other, "b"))]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        assert receive(cloud, UP + "telemetry/a", 150) == list(range(150))
        assert receive(cloud, UP + "telemetry/b", 150) == list(range(150))


def test_messages_at_the_size_limit_go_both_ways_and_larger_ones_are_dropped(forwarder, sensor, cloud):
    """FWD-20: max_message is the topic and the payload, on the side the
    message comes from up, and with the local topic down."""
    device = forwarder
    up_topic = "cloud/out/sensors/big/data"
    sensor.publish(up_topic, b"u" * (MAX_MESSAGE - len(up_topic)), qos=1)
    sensor.publish(up_topic, b"v" * (MAX_MESSAGE - len(up_topic) + 1), qos=1)
    sensor.publish(up_topic, b"after", qos=1)
    message = cloud.wait_for_publish(UP + "telemetry/big")
    assert message.payload == b"u" * (MAX_MESSAGE - len(up_topic))
    assert cloud.wait_for_publish(UP + "telemetry/big").payload == b"after"   # the larger one dropped

    down_topic = "cloud/in/actuators/big"
    cloud.publish(DOWN + "cmd/big", b"d" * (MAX_MESSAGE - len(down_topic)), qos=1)
    cloud.publish(DOWN + "cmd/big", b"e" * (MAX_MESSAGE - len(down_topic) + 1), qos=1)
    cloud.publish(DOWN + "cmd/big", b"after", qos=1)
    message = sensor.wait_for_publish(down_topic)
    assert message.payload == b"d" * (MAX_MESSAGE - len(down_topic))
    assert sensor.wait_for_publish(down_topic).payload == b"after"
    counts = stats(device)
    assert counts["up_dropped"] == 1 and counts["down_dropped"] == 1


def reconnect_with_connack(mqtt_proxy, **props) -> None:
    """The device's next connection, its CONNACK with these properties,
    played by the proxy."""
    connack = mqtt_proxy.intercept("CONNACK", sender="server")
    mqtt_proxy.drop_connections()
    caught = connack.wait(timeout=20)
    fields = dict(caught.fields)
    fields["properties"] = {**fields.get("properties", {}), **props}
    caught.replace(Packet("CONNACK", fields))


def reconnect_with_packet_limit(mqtt_proxy, limit: int) -> None:
    """The device's next connection, its CONNACK with this Maximum Packet
    Size, played by the proxy."""
    reconnect_with_connack(mqtt_proxy, maximum_packet_size=limit)


def test_a_message_over_one_servers_limit_waits_for_the_next_connection(forwarder, mqtt_proxy, sensor, cloud):
    """FWD-20, cloud-interop.md question 2: a server's Maximum Packet Size is
    its word. Played by the proxy, a CONNACK with a small one: a message
    within the profile's limit but over it waits, later ones pass it, and
    the next connection, with the broker's own limit, takes it."""
    device = forwarder
    topic = "cloud/out/sensors/big/data"
    reconnect_with_packet_limit(mqtt_proxy, 256)

    sensor.publish(topic, b"b" * 400, qos=1)
    sensor.publish("cloud/out/sensors/small/data", b"after", qos=1)
    assert cloud.wait_for_publish(UP + "telemetry/small").payload == b"after"   # past the one waiting
    device.wait_for_log("fwd.over_server", rule="telemetry", bytes=400, limit=256)
    cloud.expect_no_publish(UP + "telemetry/big", duration=1)

    mqtt_proxy.drop_connections()   # the next CONNACK is the broker's own
    assert cloud.wait_for_publish(UP + "telemetry/big", timeout=20).payload == b"b" * 400
    counts = stats(device)
    assert counts["over_server"] == 1 and counts["up_dropped"] == 0


def test_a_retained_value_keeps_its_order_across_a_small_servers_limit(forwarder, mqtt_proxy, sensor, cloud):
    """Cloud-interop.md question 3: nothing overtakes an older message on its
    cloud topic. A newer retained value behind one too large for this
    server waits with it, so the cloud keeps the newer one, not a stale
    one that a server advertising a small limit could have planted."""
    device = forwarder
    reconnect_with_packet_limit(mqtt_proxy, 256)
    sensor.publish("cloud/out/stats/s1", b"o" * 400, qos=1, retain=True)
    sensor.publish("cloud/out/stats/s1", b"newer", qos=1, retain=True)
    device.wait_for_log("fwd.over_server", rule="stats", bytes=400, limit=256)
    cloud.expect_no_publish(UP + "stats/s1", duration=1)   # the newer one waits behind it

    mqtt_proxy.drop_connections()   # the next CONNACK is the broker's own
    assert cloud.wait_for_publish(UP + "stats/s1", timeout=20).payload == b"o" * 400
    assert cloud.wait_for_publish(UP + "stats/s1").payload == b"newer"


def test_a_retained_value_waits_for_a_server_that_keeps_it(forwarder, mqtt_proxy, sensor, cloud):
    """FWD-12, cloud-interop.md question 4: a server's Retain Available is
    its word. Played by the proxy, a CONNACK with Retain Available 0: a
    retained message waits, rather than go without its flag and leave the
    cloud's older retained value standing; others pass it, and the next
    connection, with the broker's own CONNACK, takes it flagged."""
    device = forwarder
    sensor.publish("cloud/out/stats/s2", b"old", qos=1, retain=True)
    assert cloud.wait_for_publish(UP + "stats/s2").payload == b"old"
    reconnect_with_connack(mqtt_proxy, retain_available=0)
    device.wait_for_log("fwd.cloud_limits", retain=False)

    sensor.publish("cloud/out/stats/s2", b"new", qos=1, retain=True)
    sensor.publish("cloud/out/sensors/r2/data", b"after", qos=1)
    assert cloud.wait_for_publish(UP + "telemetry/r2").payload == b"after"   # past the one waiting
    cloud.expect_no_publish(UP + "stats/s2", duration=1)

    mqtt_proxy.drop_connections()   # the next CONNACK is the broker's own
    got = cloud.wait_for_publish(UP + "stats/s2", timeout=20)
    while got.payload == b"old":   # its PUBACK lost in the drop: sent again, and it waited too
        got = cloud.wait_for_publish(UP + "stats/s2", timeout=20)
    assert got.payload == b"new" and got.retain
    cloud.expect_no_publish(UP + "stats/s2", duration=1)   # nothing older after it
    counts = stats(device)
    assert counts["no_retain"] >= 1 and counts["up_dropped"] == 0


def test_a_cloud_that_takes_fewer_at_once_than_the_window_loses_nothing(forwarder, mqtt_proxy, sensor, cloud):
    """FWD-35: a server's Receive Maximum is its word. Played by the proxy, a
    CONNACK with one below the window: the forwarder says so, and never has
    more in flight."""
    device = forwarder
    reconnect_with_connack(mqtt_proxy, receive_maximum=4)
    device.wait_for_log("fwd.window", window=WINDOW, limit=4, level="warn")

    puback = mqtt_proxy.intercept("PUBACK", sender="server")   # and so every later one
    before = len(mqtt_proxy.packets("PUBLISH", sender="client"))
    for i in range(30):
        sensor.publish("cloud/out/sensors/w4/data", {"seq": i}, qos=1)
    held = puback.wait(timeout=5)
    time.sleep(0.5)
    assert len(mqtt_proxy.packets("PUBLISH", sender="client")) - before == 4
    held.forward()
    assert receive(cloud, UP + "telemetry/w4", 30) == list(range(30))
    assert stats(device)["up_dropped"] == 0


def test_the_retain_flag_goes_only_where_a_rule_asks(forwarder, sensor, cloud):
    """FWD-12, end to end: the stats and config rules ask for it; the others
    don't."""
    sensor.publish("cloud/out/stats/cpu/load", "0.5", qos=1, retain=True)
    sensor.publish("cloud/out/sensors/r/data", {"seq": 1}, qos=1, retain=True)
    assert cloud.wait_for_publish(UP + "stats/cpu/load").retain
    assert not cloud.wait_for_publish(UP + "telemetry/r").retain

    cloud.publish(DOWN + "cfg/mode", "eco", qos=1, retain=True)
    cloud.publish(DOWN + "cmd/valve/1", "open", qos=1, retain=True)
    assert sensor.wait_for_publish("cloud/in/config/mode").retain
    assert not sensor.wait_for_publish("cloud/in/actuators/valve/1").retain


def test_the_publish_rate_holds_the_messages_back_and_loses_none(device, tmp_path, local_broker, sensor, cloud):
    """FWD-18: at publish_per_s, the rest wait in the window and the local
    broker, as a stall of cause rate."""
    path = local_file(tmp_path, f"unix:{local_broker.unix}", limits={"publish_per_s": 5})
    device.start(*NO_LIMIT, "--forwarder", path)
    wait_ready(device)
    for i in range(20):
        sensor.publish("cloud/out/sensors/s/data", {"seq": i}, qos=1)
    first = cloud.wait_for_publish(UP + "telemetry/s", 30)
    rest = [cloud.wait_for_publish(UP + "telemetry/s", 30) for _ in range(19)]
    assert [m.json()["seq"] for m in [first, *rest]] == list(range(20))
    assert rest[-1].record.mono_time - first.record.mono_time >= 2.5   # 20 at 5 a second
    device.wait_for_log("fwd.stall", cause="rate", timeout=10)


def test_a_full_down_buffer_drops_the_oldest_and_keeps_the_newest(device, tmp_path, local_broker, sensor, cloud):
    """FWD-17: while the local broker is away, the down buffer fills; QoS 0
    goes first, then the oldest QoS 1, each counted."""
    path = local_file(tmp_path, f"unix:{local_broker.unix}", memory={"window": WINDOW, "down_buffer_kib": 2})
    device.start(*NO_LIMIT, "--forwarder", path)
    wait_ready(device)
    local_broker.stop()
    device.wait_for_log("fwd.local", local_state="idle", timeout=10)
    pad = "p" * 300
    cloud.publish(DOWN + "cmd/valve/1", {"qos0": True, "pad": pad}, qos=0)
    for i in range(10):
        cloud.publish(DOWN + "cmd/valve/1", {"seq": i, "pad": pad}, qos=1)
    time.sleep(1)   # the client has them all, and acknowledged them
    local_broker.start()
    first = sensor.wait_for_publish("cloud/in/actuators/valve/1", timeout=30).json()
    got = [first["seq"]]
    while True:
        try:
            got.append(sensor.wait_for_publish("cloud/in/actuators/valve/1", timeout=2).json()["seq"])
        except ExpectationFailed:   # the last has come
            break
    assert 0 < len(got) < 10 and got == list(range(10 - len(got), 10))   # the newest, in order
    counts = stats(device)
    assert counts["down_buffer_full"] == 11 - len(got)   # the QoS 0 one, and the oldest QoS 1


# --- The local broker ---------------------------------------------------------------------


def test_a_restarted_local_broker_is_connected_again(forwarder, journal, local_broker, cloud):
    """FWD-14: the persistent session survives the broker's restart, and
    the forwarder resumes it."""
    device = forwarder
    local_broker.restart()
    device.wait_for_log("fwd.local", local_state="ready", session_present=True, timeout=10)
    with MqttClient(journal, "127.0.0.1", local_broker.port, name="sensor2", subscribe=["cloud/in/#"]) as sensor:
        sensor.publish("cloud/out/sensors/r/data", {"seq": 7}, qos=1)
        assert receive(cloud, UP + "telemetry/r", 1) == [7]
    assert stats(device)["local_sessions_lost"] == 0


def test_a_local_broker_that_lost_the_session_is_told_apart(forwarder, journal, local_broker, cloud):
    """FWD-21: a broker that comes back without its database has none of what
    it queued. The forwarder says so, subscribes again, and goes on."""
    device = forwarder
    local_broker.stop()
    (local_broker.unix.parent / "mosquitto.db").unlink()
    local_broker.start()
    device.wait_for_log("fwd.session_lost", level="warn", timeout=10)
    device.wait_for_log("fwd.local", local_state="ready", session_present=False, timeout=10)
    with MqttClient(journal, "127.0.0.1", local_broker.port, name="sensor2", subscribe=["cloud/in/#"]) as sensor:
        sensor.publish("cloud/out/sensors/l/data", {"seq": 8}, qos=1)
        assert receive(cloud, UP + "telemetry/l", 1) == [8]
    assert stats(device)["local_sessions_lost"] == 1


def test_messages_published_while_the_forwarder_was_away_still_go(forwarder, sensor, cloud):
    """The broker queues for the forwarder's session (FWD-14)."""
    device = forwarder
    device.stop()
    for i in range(10):
        sensor.publish("cloud/out/sensors/w/data", {"seq": i}, qos=1)
    device.start(*NO_LIMIT, "--forwarder", device.forwarder_file)
    assert receive(cloud, UP + "telemetry/w", 10) == list(range(10))


# --- Properties (FWD-13) ---------------------------------------------------------------------


def test_properties_go_both_ways_and_others_are_dropped(forwarder, sensor, cloud):
    """The content type, the payload format and the message expiry pass
    through; a user property doesn't."""
    sensor.publish("cloud/out/sensors/p/data", {"seq": 1}, qos=1, content_type="application/json",
                   payload_format=1, message_expiry=60, user_properties=[("k", "v")])
    message = cloud.wait_for_publish(UP + "telemetry/p")
    assert (message.content_type, message.payload_format) == ("application/json", 1)
    assert 0 < message.message_expiry <= 60
    assert message.user_properties == []

    cloud.publish(DOWN + "cmd/valve/1", "open", qos=1, content_type="text/plain", payload_format=1,
                  message_expiry=60, user_properties=[("k", "v")])
    message = sensor.wait_for_publish("cloud/in/actuators/valve/1")
    assert (message.content_type, message.payload_format) == ("text/plain", 1)
    assert 0 < message.message_expiry <= 60
    assert message.user_properties == []

    sensor.publish("cloud/out/sensors/p/data", {"seq": 2}, qos=1)   # none: none added
    message = cloud.wait_for_publish(UP + "telemetry/p")
    assert (message.content_type, message.payload_format, message.message_expiry) == (None, None, None)


def test_a_message_that_runs_out_while_the_cloud_is_away_is_dropped(forwarder, sensor, cloud, link):
    """Up: the expiry counts down in the forwarder's window, and a message
    that ran out there never goes (FWD-13)."""
    device = forwarder
    link.refuse_connections()
    link.drop_connections()
    device.wait_for_log("conn.failed", timeout=10)   # reconnecting, refused
    sensor.publish("cloud/out/sensors/e/data", {"seq": 1}, qos=1, message_expiry=1)
    sensor.publish("cloud/out/sensors/e/data", {"seq": 2}, qos=1, message_expiry=600)
    time.sleep(2.5)
    link.accept_connections()
    message = cloud.wait_for_publish(UP + "telemetry/e", timeout=30)
    assert message.json() == {"seq": 2}
    assert 0 < message.message_expiry < 600
    cloud.expect_no_publish(UP + "telemetry/e", duration=1)
    counts = stats(device)
    assert counts["up_expired"] == 1 and counts["up_forwarded"] == 1


def test_a_message_that_runs_out_while_the_local_broker_is_away_is_dropped(forwarder, local_broker, sensor, cloud):
    """Down: the expiry counts down in the down buffer (FWD-13)."""
    device = forwarder
    local_broker.stop()
    device.wait_for_log("fwd.local", local_state="idle", timeout=10)
    cloud.publish(DOWN + "cmd/valve/1", "late", qos=1, message_expiry=1)
    cloud.publish(DOWN + "cmd/valve/1", "kept", qos=1, message_expiry=600)
    time.sleep(2.5)
    local_broker.start()
    message = sensor.wait_for_publish("cloud/in/actuators/valve/1", timeout=30)
    assert message.payload == b"kept"
    assert 0 < message.message_expiry < 600
    sensor.expect_no_publish("cloud/in/#", duration=1)
    counts = stats(device)
    assert counts["down_expired"] == 1 and counts["down_forwarded"] == 1


# --- Rule sets ---------------------------------------------------------------------------------

OVERLAPPING = [
    {"name": "a", "dir": "up", "from": "x/#", "to": "a/{#}"},
    {"name": "b", "dir": "up", "from": "x/+", "to": "b/{2}"},
]


def test_a_local_file_with_overlapping_rules_is_refused(device, tmp_path, local_broker):
    """FWD-9, FWD-28: iotc-ref won't start on a rule set that is refused."""
    device.start(*NO_LIMIT, "--forwarder", local_file(tmp_path, f"unix:{local_broker.unix}", OVERLAPPING))
    event = device.wait_for_log("fwd.rules", cfg_result="refused")
    assert event.fields["fwd_why"] == "overlap" and event.fields["rule"] == "b"
    device.wait_for_exit(code=1)


def test_overlapping_local_namespaces_are_refused(device, tmp_path, local_broker):
    """FWD-10: the forwarder would read back what it writes."""
    path = local_file(tmp_path, f"unix:{local_broker.unix}",
                      namespaces={"local_up": "cloud/", "local_down": "cloud/in/"})  # fmt: skip
    device.start(*NO_LIMIT, "--forwarder", path)
    assert device.wait_for_log("fwd.failed").fields["fwd_why"] == "namespace"
    device.wait_for_exit(code=1)


def test_a_forwarder_without_a_publish_limit_doesnt_start(device, tmp_path, local_broker):
    """FWD-36: no default is right for a device that forwards for others."""
    device.start("--forwarder", local_file(tmp_path, f"unix:{local_broker.unix}"))
    assert device.wait_for_log("fwd.failed").fields["fwd_why"] == "publish_limit"
    device.wait_for_exit(code=1)


# --- The rules from the cloud (FWD-25 to FWD-31) ------------------------------------------------


def test_the_cloud_changes_the_rules_and_a_bad_set_is_rejected(device, tmp_path, local_broker, sensor,
                                                                           cloud, handler):  # fmt: skip
    """The fwd domain in CBOR, through the PoC's cloud: a new device has
    the empty map, no rules (FWD-31); a set is checked whole (FWD-28) and
    a rejected one keeps the old; the rule set in use is the content's
    hash, as the cloud has it (FWD-30)."""
    bridge = Bridge(cloud, SERIAL)
    device.start(*RECONCILING, "--state-dir", tmp_path,
                 *NO_LIMIT, "--forwarder", local_file(tmp_path, f"unix:{local_broker.unix}", cloud_rules=True))  # fmt: skip
    assert bridge.registered(handler)["domain_bytes"] == 16384   # the forwarder's build
    report = bridge.take("state")
    assert report["domains"]["fwd"]["content"] == h(EMPTY)
    wait_ready(device)
    sensor.publish("cloud/out/sensors/t1/data", {"seq": 0}, qos=1)
    cloud.expect_no_publish(UP + "#", duration=1.5)   # no rules yet: dropped, not forwarded

    bridge.desire({"rules": RULES}, domain="fwd")
    device.wait_for_log("fwd.rules", rule_set=h(dcbor.encode({"rules": RULES})).hex(), cfg_result="applied")
    assert bridge.take("state")["domains"]["fwd"]["n"] == 1
    bridge.desire({"rules": OVERLAPPING}, domain="fwd")
    assert bridge.take("state")["rejected"] == 2
    device.wait_for_log("fwd.rules", cfg_result="refused", fwd_why="overlap")
    sensor.publish("cloud/out/sensors/t1/data", {"seq": 1}, qos=1)
    assert receive(cloud, UP + "telemetry/t1", 1) == [1]   # the old set still forwards

    every = {"rules": [{"name": "telemetry", "dir": "up", "from": "sensors/#", "to": "all/{#}"}]}
    bridge.replace(every, domain="fwd")   # the cloud holds a rejected domain until someone decides
    assert bridge.take("state")["domains"]["fwd"]["n"] == 3
    sensor.publish("cloud/out/sensors/t1/data", {"seq": 2}, qos=1)
    assert receive(cloud, UP + "all/t1/data", 1) == [2]
    counts = stats(device)
    assert counts["rule_set"] == h(dcbor.encode(every)).hex()
    assert counts["up_forwarded"] == 2
    assert counts["up_no_rule"] == 1   # the one before the cloud's rules


def test_the_clouds_rules_are_kept_across_a_restart(device, tmp_path, local_broker, sensor, cloud,
                                                               handler):  # fmt: skip
    """Applied from storage at start: the set forwards before the cloud
    sends anything (RCN-12, RCN-14)."""
    bridge = Bridge(cloud, SERIAL)
    options = (*RECONCILING, "--state-dir", tmp_path,
               *NO_LIMIT, "--forwarder", local_file(tmp_path, f"unix:{local_broker.unix}", cloud_rules=True))  # fmt: skip
    device.start(*options)
    bridge.registered(handler)
    bridge.take("state")
    every = {"rules": [{"name": "telemetry", "dir": "up", "from": "sensors/#", "to": "all/{#}"}]}
    bridge.desire(every, domain="fwd")
    bridge.take("state")
    assert device.stop().code == 0

    device.start(*options)
    device.wait_for_log("fwd.rules", rule_set=h(dcbor.encode(every)).hex(), cfg_result="applied")
    bridge.registered(handler)   # the gate (REG-8)
    wait_ready(device)
    sensor.publish("cloud/out/sensors/t1/data", {"seq": 1}, qos=1)
    assert receive(cloud, UP + "all/t1/data", 1) == [1]


def test_rules_in_the_local_file_are_refused_with_registration(device, tmp_path, local_broker):
    """FWD-31, CFG-10: with registration the rules are the cloud's, so a
    forgotten local set can't forward behind its back."""
    device.start(*RECONCILING, "--state-dir", tmp_path, *NO_LIMIT, "--forwarder", local_file(tmp_path, f"unix:{local_broker.unix}"))
    device.wait_for_log("app.config_error")
    device.wait_for_exit(code=2)


# --- A site gateway's domains (docs/site-contract.md) -------------------------------------------


def site_list(devices: dict, gateway: str = SERIAL) -> dict:
    return {"site": "site-12", "gateways": {gateway: {}, "GW-0002": {}}, "devices": devices}


READINGS = {"topics": {"+/telemetry": {"wait_ms": 600000, "live_ms": 250}, "+/event": {"wait_ms": 250}}}


def valid(domain: str, content: dict) -> bytes:
    """A content that the contract allows, in CBOR."""
    payload_validator(f"recon/domains/{domain}.schema.json").validate(content)
    return dcbor.encode(content)


def test_a_sites_domains_are_left_in_files(device, tmp_path, local_broker, cloud, handler):
    """--site-dir: each content as the cloud sent it, byte for byte, up to the
    largest; a list without this gateway, and readings that would store the
    store's own batches, are rejected, and the files stay."""
    bridge, site = Bridge(cloud, SERIAL), tmp_path / "site"
    site.mkdir()
    device.start(*RECONCILING, "--state-dir", tmp_path, *NO_LIMIT, "--site-dir", site,
                 "--forwarder", local_file(tmp_path, f"unix:{local_broker.unix}", cloud_rules=True))  # fmt: skip
    limit = bridge.registered(handler)["domain_bytes"]
    assert {"site", "readings"} <= set(bridge.take("state")["domains"])
    assert list(site.iterdir()) == []   # nobody has configured them

    # As many devices as the contract says that fit.
    full = site_list({f"SN-{n:09d}": {"released": True} for n in range(680)})
    content = valid("site", full)
    assert limit - 40 < len(content) <= limit
    bridge.desire(full, domain="site")
    assert bridge.take("state")["domains"]["site"]["n"] == 1
    assert (site / "site.cbor").read_bytes() == content
    bridge.desire(READINGS, domain="readings")
    assert bridge.take("state")["domains"]["readings"]["n"] == 1
    assert (site / "readings.cbor").read_bytes() == valid("readings", READINGS)

    bridge.desire(site_list({}, gateway="GW-0003"), domain="site")
    assert bridge.take("state")["rejected"] == 2
    bridge.desire({"topics": {"+/#": {"wait_ms": 250}}}, domain="readings")
    assert bridge.take("state")["rejected"] == 2
    assert (site / "site.cbor").read_bytes() == content
    assert (site / "readings.cbor").read_bytes() == valid("readings", READINGS)
    assert sorted(f.name for f in site.iterdir()) == ["readings.cbor", "site.cbor"]


def test_a_sites_files_outlive_a_lost_domain(device, tmp_path, local_broker, cloud, handler):
    """The files are written again at each start. A gateway whose kept
    domains are lost starts from the empty map, and the file stays: the site
    goes on with its last list (site-contract.md, 5.4)."""
    bridge, site, state = Bridge(cloud, SERIAL), tmp_path / "site", tmp_path / "state"
    site.mkdir()
    state.mkdir()
    options = (*RECONCILING, "--state-dir", state, *NO_LIMIT, "--site-dir", site,
               "--forwarder", local_file(tmp_path, f"unix:{local_broker.unix}", cloud_rules=True))  # fmt: skip
    device.start(*options)
    bridge.registered(handler)
    bridge.take("state")
    content = site_list({"SN-0041": {"released": True}, "SN-0042": {}})   # SERIAL is the gateway
    bridge.desire(content, domain="site")
    bridge.take("state")
    device.wait_for_log("app.site_domain", domain="site", file="written")
    assert device.stop().code == 0

    (site / "site.cbor").unlink()
    device.start(*options)
    device.wait_for_log("app.site_domain", domain="site", file="written")
    assert (site / "site.cbor").read_bytes() == valid("site", content)
    device.stop()

    shutil.rmtree(state)
    state.mkdir()
    device.start(*options)
    device.wait_for_log("app.site_domain", domain="site", file="kept")
    assert (site / "site.cbor").read_bytes() == valid("site", content)
    device.stop()

    # A folder that isn't there: said, and the client goes on.
    shutil.rmtree(site)
    device.start(*options)
    device.wait_connected()
    bridge.registered(handler)
    bridge.take("state")
    bridge.replace(content, domain="site")
    device.wait_for_log("app.site_domain", domain="site", file="failed")


def test_a_site_needs_registration_and_a_forwarder(device, tmp_path, local_broker):
    path = local_file(tmp_path, f"unix:{local_broker.unix}", cloud_rules=True)
    for options in ((*RECONCILING, "--state-dir", tmp_path), ("--forwarder", path)):
        device.start(*options, *NO_LIMIT, "--site-dir", tmp_path)
        device.wait_for_log("app.config_error")
        device.wait_for_exit(code=2)


# --- Logs ---------------------------------------------------------------------------------


def test_the_logs_hold_no_secrets(device, tmp_path, local_broker, sensor, cloud, journal):
    """LOG-4: neither the token's PIN, nor the local broker's password, nor
    a payload appears in anything the device writes. The journal removes a
    registered secret (the harness registers the PIN) from every record and
    marks the record, so a leak shows as the mark; payloads are searched
    for."""
    password = "fwd-password-7c1e"
    marker = "payload-marker-5a9d"
    journal.add_secret(password, "local password")
    secret_file = tmp_path / "local.password"
    secret_file.write_text(password + "\n")
    path = local_file(tmp_path, f"unix:{local_broker.unix}")
    config = json.loads(path.read_text())
    config["local"] |= {"username": "forwarder", "password_file": str(secret_file)}
    path.write_text(json.dumps(config))

    device.start(*NO_LIMIT, "--forwarder", path)
    wait_ready(device)
    sensor.publish("cloud/out/sensors/t1/data", {"m": marker}, qos=1)
    cloud.wait_for_publish(UP + "telemetry/t1")
    sensor.publish("cloud/out/other/thing", marker, qos=1)   # dropped: no rule
    cloud.publish(DOWN + "cmd/valve/1", marker, qos=1)
    sensor.wait_for_publish("cloud/in/actuators/valve/1")
    cloud.publish(DOWN + "nothing/here", marker, qos=1)       # dropped: no rule
    counts = stats(device)
    assert counts["up_no_rule"] == 1 and counts["down_dropped"] == 1

    records = [r for r in journal.records() if r.channel == device.name]
    assert records
    for r in records:
        text = json.dumps(r.attributes) + (r.body or b"").decode(errors="replace")
        assert "removed" not in r.attributes, f"a secret in the device's {r.type}: {text}"
        assert marker not in text, f"a payload in the device's {r.type}: {text}"
