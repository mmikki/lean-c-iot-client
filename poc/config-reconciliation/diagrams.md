# Sequence diagrams

Made by [`diagrams.py`](diagrams.py) from the simulation's own messages, with their sizes as deterministic CBOR. Each message is labelled with its topic, whose last part is its type, then what matters of its payload; every message is QoS 0. The topics are provisional (the draft, section 3). Hashes are shown by their first four hexadecimal digits. Each device here has two domains, `telemetry` and `debug`.

## First connection

A device whose factory wrote no configuration: it reports the empty domain, and the cloud sends the product's profile.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.1, full: debug n=0 e=0 content c19a / telemetry n=0 e=0 content c19a (124 B)
    Note over C: debug: pending
    Note over C: telemetry: pending
    C->>D: c2d/SN-1/cfg/state/ack · report 1.1 stored (13 B)
    C->>D: c2d/SN-1/cfg/change · debug n=1 expect n=0 e=0: level=3 (55 B)
    C->>D: c2d/SN-1/cfg/change · telemetry n=1 expect n=0 e=0: enabled=True, interval_s=60 (74 B)
    D->>C: d2c/SN-1/cfg/state · report 1.2: debug n=1 e=0 content f53f (68 B)
    Note over C: debug: ok
    D->>C: d2c/SN-1/cfg/state · report 1.3: telemetry n=1 e=0 content 11b5 (72 B)
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.2 stored (13 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.3 stored (13 B)
```

## Failed write

The cloud receives a report, records it, and acknowledges it only once the database write has succeeded. Here the write fails: nothing is acknowledged, the device's resend timer sends the domain's state again, in a new report, and the second write succeeds.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.1 stored (13 B)
    T->>D: edit debug
    D->>C: d2c/SN-1/cfg/state · report 1.2: debug n=0 e=1 content d310 (68 B)
    Note over C: database: write failed, not acknowledged
    D->>C: d2c/SN-1/cfg/audit · 1 event, 0 lost (120 B)
    C->>D: c2d/SN-1/cfg/audit/ack · events up to 1 stored (9 B)
    Note over D: resend timers
    D->>C: d2c/SN-1/cfg/state · report 1.3: debug n=0 e=1 content d310 (68 B)
    Note over C: debug: fetching
    C->>D: c2d/SN-1/cfg/state/ack · report 1.3 stored (13 B)
    C->>D: c2d/SN-1/cfg/fetch · debug d310 (39 B)
    D->>C: d2c/SN-1/cfg/content · debug (42 B)
    Note over C: debug: drifted
```

## Local edit adopted

A technician's edit: reported with its audit event, fetched, marked as drift; the agent adopts it with a rebase.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.1 stored (13 B)
    T->>D: edit debug
    D->>C: d2c/SN-1/cfg/state · report 1.2: debug n=0 e=1 content d310 (68 B)
    Note over C: debug: fetching
    D->>C: d2c/SN-1/cfg/audit · 1 event, 0 lost (120 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.2 stored (13 B)
    C->>D: c2d/SN-1/cfg/fetch · debug d310 (39 B)
    C->>D: c2d/SN-1/cfg/audit/ack · events up to 1 stored (9 B)
    D->>C: d2c/SN-1/cfg/content · debug (42 B)
    Note over C: debug: drifted
    O->>C: agent: adopt debug
    C->>D: c2d/SN-1/cfg/change · debug n=1 expect n=0 e=1: rebase d310 (62 B)
    D->>C: d2c/SN-1/cfg/state · report 1.3: debug n=1 e=0 content d310 (68 B)
    Note over C: debug: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.3 stored (13 B)
```

## Conflict

While the device is offline, the operator changes a domain and a technician edits it: the change arrives expecting no edits, and is refused; the agent decides.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.1 stored (13 B)
    Note over D: disconnected
    O->>C: operator: wants debug level: 2
    T->>D: edit debug
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.2, full: debug n=0 e=1 content d310 / telemetry n=0 e=0 content 11b5 (124 B)
    Note over C: debug: conflict
    D->>C: d2c/SN-1/cfg/audit · 1 event, 0 lost (120 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.2 stored (13 B)
    C->>D: c2d/SN-1/cfg/audit/ack · events up to 1 stored (9 B)
    O->>C: agent: replace debug
    C->>D: c2d/SN-1/cfg/change · debug n=2 expect n=0 e=1: level=4 (55 B)
    D->>C: d2c/SN-1/cfg/state · report 1.3: debug n=2 e=0 content 135c (68 B)
    Note over C: debug: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.3 stored (13 B)
```

## Lost change

A change for a device that is away: at QoS 0 nothing holds it, and it is lost. The device's full report at its return shows it never came, and the cloud sends it again.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.1 stored (13 B)
    Note over D: disconnected
    O->>C: operator: wants debug level: 4
    Note over D: offline: the change is lost
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.2, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.2 stored (13 B)
    C->>D: c2d/SN-1/cfg/change · debug n=2 expect n=0 e=0: level=4 (55 B)
    D->>C: d2c/SN-1/cfg/state · report 1.3: debug n=2 e=0 content 135c (68 B)
    Note over C: debug: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.3 stored (13 B)
```

## Resend and edit back

ABA: the cloud's resend timer sends change 1 again as the device returns, and it is applied; the device's full report, sent before it, arrives after it, so the cloud takes change 1 as lost and sends change 2. A technician edits back to the old value, and change 2 is refused: it expects the counts from before change 1, not the old bytes.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.1 stored (13 B)
    Note over D: disconnected
    O->>C: operator: wants debug level: 4
    Note over D: connected
    Note over D: resend timer in the cloud
    C->>D: c2d/SN-1/cfg/change · debug n=1 expect n=0 e=0: level=4 (55 B)
    D->>C: d2c/SN-1/cfg/state · report 1.2, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    T->>D: edit debug
    D->>C: d2c/SN-1/cfg/state · report 1.3: debug n=1 e=0 content 135c (68 B)
    Note over C: debug: ok
    D->>C: d2c/SN-1/cfg/state · report 1.4: debug n=1 e=1 content f53f (68 B)
    Note over C: debug: drifted
    D->>C: d2c/SN-1/cfg/audit · 1 event, 0 lost (120 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.2 stored (13 B)
    C->>D: c2d/SN-1/cfg/change · debug n=2 expect n=0 e=0: level=4 (55 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.3 stored (13 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.4 stored (13 B)
    C->>D: c2d/SN-1/cfg/audit/ack · events up to 1 stored (9 B)
    D->>C: d2c/SN-1/cfg/state · report 1.5: debug n=1 e=1 content f53f (68 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.5 stored (13 B)
```

## Firmware update over drift

An incompatible schema change on a domain with local edits: the device converts its content and reports where it came from; its base stays in the old schema; the cloud converts it to compare. The agent reverts: the device gets the desired version, converted.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 1.1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (124 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 1.1 stored (13 B)
    T->>D: edit telemetry
    D->>C: d2c/SN-1/cfg/state · report 1.2: telemetry n=0 e=1 content 371c (72 B)
    Note over C: telemetry: fetching
    D->>C: d2c/SN-1/cfg/audit · 1 event, 0 lost (124 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 1.2 stored (13 B)
    C->>D: c2d/SN-1/cfg/fetch · telemetry 371c (43 B)
    C->>D: c2d/SN-1/cfg/audit/ack · events up to 1 stored (9 B)
    D->>C: d2c/SN-1/cfg/content · telemetry (60 B)
    Note over C: telemetry: drifted
    Note over D: restart
    Note over D: firmware: telemetry schema 1 to 3
    Note over D: connected
    D->>C: d2c/SN-1/cfg/state · report 2.1, full: debug n=0 e=0 content f53f / telemetry n=0 e=1 content e844 from schema 1 (163 B)
    C->>D: c2d/SN-1/cfg/state/ack · report 2.1 stored (13 B)
    O->>C: agent: revert telemetry
    C->>D: c2d/SN-1/cfg/change · telemetry n=1 expect n=0 e=1: enabled=True, interval_ms=60000 (77 B)
    D->>C: d2c/SN-1/cfg/state · report 2.2: telemetry n=1 e=0 content 68f3 (72 B)
    Note over C: telemetry: ok
    C->>D: c2d/SN-1/cfg/state/ack · report 2.2 stored (13 B)
```

