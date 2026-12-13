"""Sequence diagrams of the model, from the simulation's own messages:
each scenario runs in a World that records what it delivers, and is
written as a Mermaid diagram.

    python3 poc/config-reconciliation/diagrams.py > poc/config-reconciliation/diagrams.md
    python3 poc/config-reconciliation/diagrams.py --html > build/diagrams.html

The Markdown renders on GitHub, and in VS Code with a Mermaid extension.
The HTML page loads Mermaid from a CDN when opened in a browser.
"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(__file__))

import dcbor   # noqa: E402
from sim import World   # noqa: E402

FIRMWARE = {"telemetry": 1, "debug": 1}   # two domains, to keep the diagrams readable
SN = "SN-1"


def short(key: bytes) -> str:
    return key.hex()[:4]


def values(v: dict) -> str:
    return ", ".join(f"{k}={x}" for k, x in v.items())


def label(msg: dict) -> str:
    t = msg["t"]
    if t == "state":
        doms = msg["domains"]
        head = f"state, report {msg['seq']}" + (", full" if msg.get("full") else "")
        parts = []
        for d, e in doms.items():
            p = f"{d} n={e['n']} e={e['e']} content {short(e['content'])}"
            if e["base"][0] != e["schema"]:
                p += f" base in schema {e['base'][0]}"
            if "from" in e:
                p += f" from schema {e['from']['schema']}"
            parts.append(p)
        tail = f" ({msg['result']})" if "result" in msg else ""
        return head + ": " + " / ".join(parts) + tail
    if t == "change":
        what = f"rebase {short(msg['rebase'])}" if "rebase" in msg else values(dcbor.decode(msg["content"]))
        return f"change {msg['domain']} n={msg['n']} expect n={msg['expect'][0]} e={msg['expect'][1]}: {what}"
    if t == "fetch":
        return f"fetch {msg['domain']} {short(msg['hash'])}"
    if t == "content":
        return f"content {msg['domain']}" + (" missing" if "missing" in msg else "")
    if t == "audit":
        return f"audit: {len(msg['events'])} events, {msg['lost']} lost"
    if t == "audit_ack":
        return f"audit ack up to {msg['seq']}"
    return t


def mermaid(trace: list) -> str:
    out = ["sequenceDiagram",
           "    participant T as Technician", "    participant D as Device",
           "    participant C as Cloud", "    participant O as Operator or agent"]
    for kind, _serial, what, size in trace:
        if kind == "up":
            out.append(f"    D->>C: {label(what)} ({size} B)")
        elif kind == "down":
            out.append(f"    C->>D: {label(what)} ({size} B)")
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
    """The session expires while the device is away, and the change in it
    is lost: the device's full report at its return shows it never came, and
    the cloud sends it again."""
    w = world()
    w.connect(SN)
    w.disconnect(SN)
    w.desire(SN, "debug", {"level": 4})
    w.down[SN].clear()
    w.note("link", SN, "the session expired: the change is lost")
    w.connect(SN)
    return w


def resend_and_edit_back():
    """ABA: a change is sent again while its first copy is still on its
    way; the first is applied, a technician edits back to the old value,
    and the second copy is refused, since it expects the counts from
    before the first."""
    w = world()
    w.connect(SN)
    w.disconnect(SN)
    w.desire(SN, "debug", {"level": 4})
    dev = w.devices[SN]
    w.note("link", SN, "connected")
    dev.connect()
    w._to_cloud(SN, dcbor.encode(dev.out.pop(0)))        # the full report first: the cloud sends again
    w.step()                                             # the first copy arrives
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


SCENARIOS = [first_connection, local_edit_adopted, conflict, lost_change, resend_and_edit_back,
             firmware_update_over_drift]


HTML = """<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>Configuration reconciliation: sequence diagrams</title>
<style>body {{ font-family: sans-serif; max-width: 72rem; margin: 2rem auto; }} p {{ max-width: 48rem; }}</style>
</head><body><h1>Sequence diagrams</h1>
{body}
<script type="module">
import mermaid from "https://cdn.jsdelivr.net/npm/mermaid@11/dist/mermaid.esm.min.mjs";
mermaid.initialize({{ startOnLoad: true, sequence: {{ wrap: true, width: 260 }} }});
</script></body></html>
"""


def html() -> str:
    import html as h
    parts = []
    for scenario in SCENARIOS:
        w = scenario()
        w.check(settled=False)
        title = scenario.__name__.replace("_", " ").capitalize()
        parts.append(f"<h2>{h.escape(title)}</h2>\n<p>{h.escape(' '.join(scenario.__doc__.split()))}</p>\n"
                     f"<pre class=\"mermaid\">\n{h.escape(mermaid(w.trace))}\n</pre>")
    return HTML.format(body="\n".join(parts))


def main() -> None:
    if "--html" in sys.argv:
        print(html())
        return
    print("# Sequence diagrams\n")
    print("Made by [`diagrams.py`](diagrams.py) from the simulation's own messages, "
          "with their sizes as deterministic CBOR. Hashes are shown by their first "
          "four hexadecimal digits. Each device here has two domains, `telemetry` "
          "and `debug`.\n")
    for scenario in SCENARIOS:
        w = scenario()
        w.check(settled=False)
        title = scenario.__name__.replace("_", " ").capitalize()
        print(f"## {title}\n\n{' '.join(scenario.__doc__.split())}\n")
        print("```mermaid\n" + mermaid(w.trace) + "\n```\n")


if __name__ == "__main__":
    main()
