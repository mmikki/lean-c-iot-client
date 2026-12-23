"""The cloud's part of a download over MQTT (docs/api-design.md, 40.4): read
the file asked for, from there, and publish what was read. That is all of
`answer`; the rest of this file is what the tests let go wrong."""

from __future__ import annotations

import json
import ssl
import threading
from collections.abc import Callable

import paho.mqtt.client as mqtt


class Pieces:
    """files: by version and place. spoil, if set, is asked for each answer:
    given its number from 1, its topic and its bytes, what to publish instead,
    as a list of (topic, bytes)."""

    def __init__(self, port: int, context: ssl.SSLContext):
        self.files: dict[tuple[str, str], bytes] = {}
        self.spoil: Callable[[int, str, bytes], list[tuple[str, bytes]]] | None = None
        self.asked: list[dict] = []
        self.ready = threading.Event()
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="pieces")
        self.client.tls_set_context(context)
        self.client.on_connect = lambda client, *_: client.subscribe("d2c/+/fw/get", 0)
        self.client.on_subscribe = lambda *_: self.ready.set()
        self.client.on_message = self._on_message
        self.client.connect("localhost", port)

    def __enter__(self) -> Pieces:
        self.client.loop_start()
        assert self.ready.wait(10), "the cloud's part has no broker"
        return self

    def __exit__(self, *_) -> None:
        self.client.disconnect()
        self.client.loop_stop()

    def answer(self, serial: str, version: str, place: str, at: int, length: int) -> tuple[str, bytes]:
        return f"c2d/{serial}/fw/{version}/{place}/{at}", self.files.get((version, place), b"")[at : at + length]

    def _on_message(self, client, userdata, message) -> None:
        question = json.loads(message.payload)
        self.asked.append(question)
        topic, data = self.answer(message.topic.split("/")[1], question["version"], question["place"],
                                  question["at"], question["len"])  # fmt: skip
        for t, d in [(topic, data)] if self.spoil is None else self.spoil(len(self.asked), topic, data):
            client.publish(t, d, qos=0)
