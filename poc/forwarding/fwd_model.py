"""A model of the forwarder for PoC-3, question 4: the design of
architecture section 11.3, on paho for both legs.

- The local leg is paho driven like libmosquitto's external loop: its own
  select(), loop_read(1), loop_write() and loop_misc(), with a persistent
  MQTT 5 session subscribed to cloud/out/# with QoS 1.
- The cloud leg stands in for the iotc client: paho, MQTT 5 over mutual
  TLS, a persistent session, `window` QoS 1 messages in flight at most,
  reconnecting after 1 to 10 s.
- Up rule: cloud/out/X becomes d2c/{serial}/fwd/X.
- A QoS 1 message takes a slot until the cloud's PUBACK. With every slot
  taken, or the cloud connection down, the forwarder stops reading; after
  `disconnect_after` it disconnects locally, keeping its session. QoS 0
  goes to the cloud only while the forwarder isn't stalled. While
  disconnected for a stall, it checks its local session every 5 s.

    python3 fwd_model.py LOCAL_PORT CLOUD_HOST CLOUD_PORT CA CERT KEY SERIAL [WINDOW]
"""

from __future__ import annotations

import os
import select
import signal
import ssl
import sys
import threading
import time

import paho.mqtt.client as mqtt
from paho.mqtt.packettypes import PacketTypes
from paho.mqtt.properties import Properties

FWD_ID = "iotc-forwarder"
LOCAL_FILTER = "cloud/out/#"
LOCAL_PREFIX = "cloud/out/"
KEEP_ALIVE = 10
DISCONNECT_AFTER = 1.0
# While disconnected for a stall, reconnect this often to check that the
# local broker still has the forwarder's session, and subscribe again if
# it hasn't (a broker that restarted without its state); 0: never.
SESSION_CHECK_S = float(os.environ.get("FWD_SESSION_CHECK_S", "5"))


def session() -> Properties:
    props = Properties(PacketTypes.CONNECT)
    props.SessionExpiryInterval = 7 * 24 * 3600
    return props


class Forwarder:
    def __init__(self, local_port: int, cloud: tuple[str, int], tls: ssl.SSLContext,
                 serial: str, window: int):
        self.local_port, self.window = local_port, window
        self.cloud_prefix = f"d2c/{serial}/fwd/"
        self.lock = threading.Lock()
        self.used = 0
        self.in_flight: set[int] = set()    # QoS 1 message IDs awaiting PUBACK
        self.early: set[int] = set()        # PUBACKs that beat publish()'s return
        self.qos0: set[int] = set()         # QoS 0 message IDs not yet reported sent
        self.stalled_at: float | None = None
        self.local_state = "reading"
        self.stop = False
        self.checked_at = 0.0

        self.cloud = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=serial,
                                 protocol=mqtt.MQTTv5)
        self.cloud.tls_set_context(tls)
        self.cloud.max_inflight_messages_set(window)
        self.cloud.reconnect_delay_set(1, 10)
        self.cloud.on_publish = self._acked
        self.cloud.connect_async(cloud[0], cloud[1], KEEP_ALIVE, clean_start=False,
                                 properties=session())
        self.cloud.loop_start()
        self.local = self._local()

    def _acked(self, client, userdata, mid, reason, props) -> None:
        # paho calls this for QoS 0 too, once sent: only QoS 1 frees a slot.
        with self.lock:
            if mid in self.qos0:
                self.qos0.discard(mid)
            elif mid in self.in_flight:
                self.in_flight.discard(mid)
                self.used -= 1
            else:
                self.early.add(mid)

    def _local(self) -> mqtt.Client:
        c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=FWD_ID, protocol=mqtt.MQTTv5)
        c.on_message = self._message
        done = {}
        c.on_connect = lambda cl, ud, flags, rc, p: done.update(rc=rc, present=flags.session_present)
        while True:
            try:
                c.connect("127.0.0.1", self.local_port, 60, clean_start=False, properties=session())
                break
            except OSError:
                time.sleep(0.2)             # the local broker is restarting
        deadline = time.monotonic() + 5
        while "rc" not in done and time.monotonic() < deadline:
            c.loop(0.01)
        if not done.get("present"):
            c.subscribe(LOCAL_FILTER, qos=1)
            c.loop(0.05)
        return c

    def _message(self, client, userdata, msg) -> None:
        topic = self.cloud_prefix + msg.topic[len(LOCAL_PREFIX):]
        with self.lock:
            if msg.qos == 0 and self._stalled():
                return                      # dropped: QoS 0 never waits (FWD-16)
            if msg.qos == 1:
                self.used += 1
        # Publish outside the lock: paho's thread takes it in _acked().
        mid = self.cloud.publish(topic, msg.payload, qos=msg.qos).mid
        with self.lock:
            if mid in self.early:           # already reported
                self.early.discard(mid)
                if msg.qos == 1:
                    self.used -= 1
            elif msg.qos == 1:
                self.in_flight.add(mid)
            else:
                self.qos0.add(mid)

    def _stalled(self) -> bool:
        return self.used >= self.window or not self.cloud.is_connected()

    def run(self) -> None:
        while not self.stop:
            now = time.monotonic()
            with self.lock:
                stalled = self._stalled()
            if stalled and self.stalled_at is None:
                self.stalled_at = now
            if not stalled:
                self.stalled_at = None

            if self.local_state == "reading" and stalled and now - self.stalled_at >= DISCONNECT_AFTER:
                self.local.disconnect()
                self.local.loop_write()
                self.local_state = "disconnected"
            elif self.local_state == "disconnected":
                if stalled:
                    if SESSION_CHECK_S and now - self.checked_at >= SESSION_CHECK_S:
                        c = self._local()       # subscribes again if the session is gone
                        c.disconnect()
                        c.loop_write()
                        self.checked_at = now
                    time.sleep(0.01)
                    continue
                self.local = self._local()
                self.local_state = "reading"

            sock = self.local.socket()
            if sock is None:                # the local broker went away
                self.local = self._local()
                continue
            rd = [sock] if not stalled else []
            wr = [sock] if self.local.want_write() else []
            r, w, _ = select.select(rd, wr, [], 0.005)
            if r:
                self.local.loop_read(1)
            if w:
                self.local.loop_write()
            if self.local.loop_misc() != mqtt.MQTT_ERR_SUCCESS or not self.local.is_connected():
                self.local = self._local()


def main(argv: list[str]) -> int:
    local_port, host, port, ca, cert, key, serial = argv[:7]
    window = int(argv[7]) if len(argv) > 7 else 20
    tls = ssl.create_default_context(cafile=ca)
    tls.load_cert_chain(cert, key)
    fwd = Forwarder(int(local_port), (host, int(port)), tls, serial, window)
    signal.signal(signal.SIGTERM, lambda *_: setattr(fwd, "stop", True))
    fwd.run()
    fwd.cloud.disconnect()
    fwd.cloud.loop_stop()
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
