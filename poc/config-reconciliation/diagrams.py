"""Sequence diagrams of the model, from the simulation's own messages:
each scenario runs in a World that records what it delivers, and is
written as a Mermaid diagram.

    python3 poc/config-reconciliation/diagrams.py > poc/config-reconciliation/diagrams.md
    python3 poc/config-reconciliation/diagrams.py --html build/diagrams

The Markdown renders on GitHub, and in VS Code with a Mermaid extension.
The HTML pages are tiny-test-harness's sequence pages, one per scenario,
with each message's topic and payload in the panel beside the diagram;
build/diagrams/index.html lists them. Their times are only the order of
delivery: the simulation has no clock between messages.
"""

from __future__ import annotations

import os
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(__file__))

import dcbor   # noqa: E402
from recon import BLOCK   # noqa: E402
from sim import World   # noqa: E402

ROOT = Path(__file__).resolve().parents[2]   # the repository, for the code card
FIRMWARE = {"telemetry": 1, "debug": 1}   # two domains, to keep the diagrams readable
SN = "SN-1"


def short(key: bytes) -> str:
    return key.hex()[:4]


def values(v: dict) -> str:
    return ", ".join(f"{k}={x}" for k, x in v.items())


def number(seq: int) -> str:
    """A report's number as its block and its count in the block: 1.3."""
    return f"{seq // BLOCK}.{seq % BLOCK}"


def summary(kind: str, msg: dict) -> str:
    """What matters of a message's payload; its type is the topic's."""
    if kind == "state":
        head = f"report {number(msg['seq'])}" + (", full" if msg.get("full") else "")
        parts = []
        for d, e in msg["domains"].items():
            p = f"{d} n={e['n']} e={e['e']} content {short(e['content'])}"
            if "from" in e:
                p += f" from schema {e['from']['schema']}"
            parts.append(p)
        tail = f" (rejects change {msg['rejected']})" if "rejected" in msg else ""
        return head + ": " + " / ".join(parts) + tail
    if kind == "change":
        what = f"rebase {short(msg['rebase'])}" if "rebase" in msg else values(dcbor.decode(msg["content"]))
        return f"{msg['domain']} n={msg['n']} expect n={msg['expect'][0]} e={msg['expect'][1]}: {what}"
    if kind == "fetch":
        return f"{msg['domain']} {short(msg['hash'])}"
    if kind == "content":
        return msg["domain"]
    if kind == "audit":
        n = len(msg['events'])
        return f"{n} event{'s' if n != 1 else ''}, {msg['lost']} lost"
    if kind == "state/ack":
        return f"report {number(msg['seq'])} stored"
    if kind == "audit/ack":
        return f"events up to {msg['seq']} stored"
    return ""


def topic(direction: str, serial: str, kind: str) -> str:
    return TOPICS[direction].format(serial=serial, t=kind)


def label(direction: str, serial: str, kind: str, msg: dict) -> str:
    """An arrow's label: the topic, then what matters of the payload."""
    return f"{topic(direction, serial, kind)} · {summary(kind, msg)}"


def mermaid(trace: list) -> str:
    out = ["sequenceDiagram",
           "    participant T as Technician", "    participant D as Device",
           "    participant C as Cloud", "    participant O as Operator or agent"]
    for kind, serial, what, size in trace:
        if kind == "up":
            out.append(f"    D->>C: {label(kind, serial, *what)} ({size} B)")
        elif kind == "down":
            out.append(f"    C->>D: {label(kind, serial, *what)} ({size} B)")
        elif kind == "cloud":
            out.append(f"    Note over C: {what}")
        elif kind == "link":
            out.append(f"    Note over D: {what}")
        elif kind == "technician":
            out.append(f"    T->>D: {what}")
        elif kind in ("operator", "agent"):
            out.append(f"    O->>C: {kind}: {what}")
    return "\n".join(line.replace("{", "").replace("}", "").replace("'", "").replace("#", "").replace(";", ",")
                     for line in out)


def world(write: bool = True) -> World:
    w = World()
    w.manufacture(SN, write=write, firmware=FIRMWARE)
    w.trace = []
    return w


# --- The scenarios --------------------------------------------------------------------

def first_connection():
    """A device whose factory wrote no configuration: it reports the empty
    domain, and the cloud sends the product's profile."""
    w = world(write=False)
    w.connect(SN)
    return w


def local_edit_adopted():
    """A technician's edit: reported with its audit event, fetched, marked
    as drift; the agent adopts it with a rebase."""
    w = world()
    w.connect(SN)
    w.edit(SN, "debug", {"level": 5})
    w.resolve(SN, "debug", "adopt")
    return w


def conflict():
    """While the device is offline, the operator changes a domain and a
    technician edits it: the change arrives expecting no edits, and is
    refused; the agent decides."""
    w = world()
    w.connect(SN)
    w.disconnect(SN)
    w.desire(SN, "debug", {"level": 2})
    w.edit(SN, "debug", {"level": 5})
    w.connect(SN)
    w.resolve(SN, "debug", "replace", {"level": 4})
    return w


def lost_change():
    """A change for a device that is away: at QoS 0 nothing holds it, and it
    is lost. The device's full report at its return shows it never came,
    and the cloud sends it again."""
    w = world()
    w.connect(SN)
    w.disconnect(SN)
    w.desire(SN, "debug", {"level": 4})
    w.note("link", SN, "offline: the change is lost")
    w.connect(SN)
    return w


def failed_write():
    """The cloud receives a report, records it, and acknowledges it only once
    the database write has succeeded. Here the write fails: nothing is
    acknowledged, the device's resend timer sends the domain's state
    again, in a new report, and the second write succeeds."""
    w = world()
    w.connect(SN)
    w.failing_writes = 1
    w.edit(SN, "debug", {"level": 5})
    return w


def resend_and_edit_back():
    """ABA: the cloud's resend timer sends change 1 again as the device
    returns, and it is applied; the device's full report, sent before it,
    arrives after it, so the cloud takes change 1 as lost and sends change
    2. A technician edits back to the old value, and change 2 is refused:
    it expects the counts from before change 1, not the old bytes."""
    w = world()
    w.connect(SN)
    w.disconnect(SN)
    w.desire(SN, "debug", {"level": 4})                  # change 1, lost: the device is away
    dev = w.devices[SN]
    w.note("link", SN, "connected")
    dev.connect()
    w._registered("SN-1", *dev.out.pop(0))               # the registration, first
    kind, full = dev.out.pop(0)                          # the full report, on its way
    w.note("link", SN, "resend timer in the cloud")
    w.cloud.resend(SN)                                   # change 1 again
    w._collect()
    w.step()                                             # change 1 arrives, and is applied
    w._to_cloud(SN, kind, dcbor.encode(full))            # the full report arrives: change 2
    w.edit(SN, "debug", {"level": 3})
    w.run()
    return w


def firmware_update_over_drift():
    """An incompatible schema change on a domain with local edits: the
    device converts its content and reports where it came from; its base
    stays in the old schema; the cloud converts it to compare. The agent
    reverts: the device gets the desired version, converted."""
    w = world()
    w.connect(SN)
    w.edit(SN, "telemetry", {"enabled": True, "interval_s": 5})
    w.restart(SN)
    w.note("link", SN, "firmware: telemetry schema 1 to 3")
    w.devices[SN].firmware_update({"telemetry": 3, "debug": 1})
    w.connect(SN)
    w.resolve(SN, "telemetry", "revert")
    return w


SCENARIOS = [first_connection, failed_write, local_edit_adopted, conflict, lost_change, resend_and_edit_back,
             firmware_update_over_drift]


# --- The harness's sequence page --------------------------------------------------------
#
# tiny-test-harness draws a test's journal as an HTML page with a panel for the
# selected record. Its template reads a JSON model of participants and steps;
# here the model is made from the simulation's trace, and drawn by the
# harness's own render().

TOPICS = {"up": "d2c/{serial}/cfg/{t}", "down": "c2d/{serial}/cfg/{t}"}   # the message type is the last part

PARTICIPANTS = [
    {"id": "technician", "label": "Technician", "role": "technician's tool, with a licence", "side": "left"},
    {"id": "device", "label": "Device", "role": "the device: its storage and reports", "side": "dut"},
    {"id": "cloud", "label": "Cloud", "role": "views, desired versions, statuses", "side": "right"},
    {"id": "agent", "label": "Operator or agent", "role": "changes and decisions", "side": "right"},
]


def diag(v, indent: int = 0) -> str:
    """CBOR's diagnostic notation (RFC 8949, section 8), with embedded
    configuration content shown decoded, as <<...>>."""
    pad = "  " * (indent + 1)
    if isinstance(v, dict):
        if not v:
            return "{}"
        items = [f"{pad}{diag(k)}: {diag(x, indent + 1)}" for k, x in v.items()]
        return "{\n" + ",\n".join(items) + "\n" + "  " * indent + "}"
    if isinstance(v, list):
        return "[" + ", ".join(diag(x, indent) for x in v) + "]"
    if isinstance(v, bytes):
        if len(v) != 16:   # not a hash: perhaps a domain's content
            try:
                return "<<" + diag(dcbor.decode(v), indent) + ">>"
            except ValueError:
                pass
        return f"h'{v.hex()}'"
    if isinstance(v, bool):
        return "true" if v else "false"
    if v is None:
        return "null"
    if isinstance(v, str):
        return '"' + v + '"'
    return str(v)


STATUS_STYLE = {"ok": "infra", "pending": "infra", "fetching": "infra", "drifted": "warn",
                "conflict": "rejected", "unknown_base": "warn", "write failed, not acknowledged": "rejected"}


def model(name: str, doc: str, trace: list) -> dict:
    steps, sent, received, connections = [], 0, 0, 0
    for i, (kind, serial, what, size) in enumerate(trace, start=1):
        step = {"seq": i, "t": i / 1000, "kind": "note", "source": "device", "target": None, "label": "",
                "detail": "", "style": "infra", "reply": False, "via": None, "phase": "test", "group": "",
                "checks": []}
        record = {"seq": i, "type": kind, "channel": serial, "attributes": {}}
        if kind in ("up", "down"):
            wire = dcbor.encode(what)
            t, what = what
            where = topic(kind, serial, t)
            step.update(kind="arrow", source="device" if kind == "up" else "cloud",
                        target="cloud" if kind == "up" else "device", label=label(kind, serial, t, what),
                        detail=f"QoS 0, {size} B",
                        style="dut" if kind == "up" else "stimulus",
                        reply=t.endswith("/ack"))
            if "rejected" in what:
                step["style"] = "rejected"
            record.update(type="mqtt.publish", direction=kind, attributes={
                "topic": where, "qos": 0, "message": t, "bytes": size, "wire": wire.hex()},
                body=diag(what), body_length=size,
                body_summary="deterministic CBOR, shown in diagnostic notation; <<...>> is a domain's content")
            sent, received = (sent + size, received) if kind == "up" else (sent, received + size)
        elif kind == "cloud":
            domain, status = what.split(": ")
            step.update(source="cloud", label=f"{domain} {status.replace('_', ' ')}",
                        style=STATUS_STYLE.get(status, "infra"))
            record.update(type="cloud.status", attributes={"domain": domain, "status": status})
        elif kind == "link":
            connections += what == "connected"
            step.update(label=what)
            record.update(type="link." + what.split(":")[0].replace(" ", "_"))
        else:
            step.update(kind="action", source="technician" if kind == "technician" else "agent",
                        target="device" if kind == "technician" else "cloud", label=f"{kind}: {what}",
                        style="stimulus")
            record.update(type=kind, attributes={"action": what})
        step["record"] = record
        steps.append(step)
    used = {p for st in steps for p in (st["source"], st["target"]) if p}
    first = {p: next(st["seq"] for st in steps if p in (st["source"], st["target"])) for p in used}
    return {
        "test": {"id": f"poc/config-reconciliation/diagrams.py::{name}", "run_id": "simulation",
                 "outcome": "passed", "message": None, "started_at": "2026-12-13T00:00:00Z",
                 "duration": None, "records": len(steps)},
        "participants": [{**p, "first_seq": first[p["id"]]} for p in PARTICIPANTS if p["id"] in used],
        "steps": steps,
        "recorded_checks": 0,
        "data_use": [{"participant": "Device", "connections": connections, "sent": sent, "received": received}],
        "data_budgets": [], "tls": [], "source": None,
        # The heading is the scenario's name; its description is its
        # docstring, in the code card.
        "title": name.replace("_", " ").capitalize(), "subtitle": name.replace("_", " ").capitalize(),
    }


def html_pages(out: str) -> None:
    """One page per scenario, drawn by the harness's template, and an index."""
    from tiny_test_harness.reports import sequence

    os.makedirs(out, exist_ok=True)
    links = []
    for scenario in SCENARIOS:
        w = scenario()
        w.check(settled=False)
        m = model(scenario.__name__, scenario.__doc__, w.trace)
        m["source"] = sequence.test_source(m["test"]["id"], ROOT)   # the scenario's code
        page = adapt(sequence.TEMPLATE.read_text())
        page = page.replace("{{TITLE}}", m["title"]).replace("{{DATA}}", _embed(m))
        with open(os.path.join(out, scenario.__name__ + ".html"), "w") as f:
            f.write(page)
        links.append(f'<li><a href="{scenario.__name__}.html">{m["title"]}</a>: '
                     f'{" ".join(scenario.__doc__.split())}</li>')
    with open(os.path.join(out, "index.html"), "w") as f:
        f.write("<!DOCTYPE html><meta charset=\"utf-8\"><title>Sequence diagrams</title>"
                "<body style=\"font-family:sans-serif;max-width:48rem;margin:2rem auto\">"
                "<h1>Configuration reconciliation: sequence diagrams</h1><ul>" + "".join(links) + "</ul>")


# The template's fixed texts speak of the harness's journal; here they are
# about the simulation. Each must be found, so that a change to the
# template shows here.
ADAPT = {
    "Bytes on the wire, including TLS, per connection the device opened.":
        "Payload bytes as deterministic CBOR, without MQTT's and TLS's own.",
    '<section class="card" id="tls-card" hidden>': '<section class="card" id="tls-card" hidden style="display:none">',
    "<li>Each row is one journal record, in the order the harness stored them. The left column is the time "
    "from the start of the test function.</li>":
        "<li>Each row is one message or action of the PoC's simulation, in the order it happened. The left "
        "column is only that order: the simulation has no clock between messages.</li>",
    "<li>Times are when the harness received or sent something, not when the device did.</li>":
        "<li>Select a message to see its topic and its payload, in CBOR's diagnostic notation. A domain's "
        "content inside a message is shown decoded, as &lt;&lt;...&gt;&gt;; hashes are 16 bytes.</li>",
    "<li>MQTT messages are drawn from the device through the broker. The journal records who received them, "
    "not who published them.</li>":
        "<li>The topics are provisional: the draft hasn't settled them (its section 4).</li>",
    "<li>The device's internal work is visible only through its log events, drawn as notes on its "
    "lifeline.</li>":
        "<li>Notes on the cloud are a domain's status changing: ok, pending, fetching, drifted, conflict, "
        "unknown base.</li>",
}


def adapt(page: str) -> str:
    for old, new in ADAPT.items():
        assert page.count(old) == 1, old
        page = page.replace(old, new)
    return page


def _embed(value) -> str:
    import json
    return json.dumps(value, separators=(",", ":")).replace("</", "<\\/")


def main() -> None:
    if "--html" in sys.argv:
        html_pages(sys.argv[sys.argv.index("--html") + 1])
        return
    print("# Sequence diagrams\n")
    print("Made by [`diagrams.py`](diagrams.py) from the simulation's own messages, "
          "with their sizes as deterministic CBOR. Each message is labelled with its "
          "topic, whose last part is its type, then what matters of its payload; "
          "every message is QoS 0. The topics are provisional (the draft, section 3). "
          "Hashes are shown by their first four hexadecimal digits. Each device here "
          "has two domains, `telemetry` and `debug`.\n")
    for scenario in SCENARIOS:
        w = scenario()
        w.check(settled=False)
        title = scenario.__name__.replace("_", " ").capitalize()
        print(f"## {title}\n\n{' '.join(scenario.__doc__.split())}\n")
        print("```mermaid\n" + mermaid(w.trace) + "\n```\n")


if __name__ == "__main__":
    main()
