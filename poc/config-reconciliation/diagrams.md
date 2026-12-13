# Sequence diagrams

Made by [`diagrams.py`](diagrams.py) from the simulation's own messages, with their sizes as deterministic CBOR. Hashes are shown by their first four hexadecimal digits. Each device here has two domains, `telemetry` and `debug`.

## First connection

A device whose factory wrote no configuration: it reports the empty domain, and the cloud sends the product's profile.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: state, report 1, full: debug n=0 e=0 content c19a / telemetry n=0 e=0 content c19a (173 B)
    Note over C: debug: pending
    Note over C: telemetry: pending
    C->>D: state ack 1: stored (18 B)
    C->>D: change debug n=1 expect n=0 e=0: level=3 (65 B)
    C->>D: change telemetry n=1 expect n=0 e=0: enabled=True, interval_s=60 (84 B)
    D->>C: state, report 2: debug n=1 e=0 content f53f (applied) (116 B)
    Note over C: debug: ok
    D->>C: state, report 3: telemetry n=1 e=0 content 11b5 (applied) (120 B)
    Note over C: telemetry: ok
    C->>D: state ack 2: stored (18 B)
    C->>D: state ack 3: stored (18 B)
```

## Failed write

The cloud receives a report, records it, and acknowledges it only once the database write has succeeded. Here the write fails: nothing is acknowledged, the device's resend timer sends the report again, and the second write succeeds.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: state, report 1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: state ack 1: stored (18 B)
    T->>D: edit debug
    D->>C: state, report 2: debug n=0 e=1 content d310 (93 B)
    Note over C: database: write failed, not acknowledged
    D->>C: audit: 1 events, 0 lost (119 B)
    C->>D: audit ack up to 1 (18 B)
    Note over D: resend timers
    D->>C: state, report 2: debug n=0 e=1 content d310 (93 B)
    Note over C: debug: fetching
    C->>D: state ack 2: stored (18 B)
    C->>D: fetch debug d310 (44 B)
    D->>C: content debug (49 B)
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
    D->>C: state, report 1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: state ack 1: stored (18 B)
    T->>D: edit debug
    D->>C: state, report 2: debug n=0 e=1 content d310 (93 B)
    Note over C: debug: fetching
    D->>C: audit: 1 events, 0 lost (119 B)
    C->>D: state ack 2: stored (18 B)
    C->>D: fetch debug d310 (44 B)
    C->>D: audit ack up to 1 (18 B)
    D->>C: content debug (49 B)
    Note over C: debug: drifted
    O->>C: agent: adopt debug
    C->>D: change debug n=1 expect n=0 e=1: rebase d310 (72 B)
    D->>C: state, report 3: debug n=1 e=0 content d310 (applied) (116 B)
    Note over C: debug: ok
    C->>D: state ack 3: stored (18 B)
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
    D->>C: state, report 1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: state ack 1: stored (18 B)
    Note over D: disconnected
    O->>C: operator: wants debug level: 2
    T->>D: edit debug
    Note over D: connected
    D->>C: state, report 2, full: debug n=0 e=1 content d310 / telemetry n=0 e=0 content 11b5 (173 B)
    Note over C: debug: conflict
    D->>C: audit: 1 events, 0 lost (119 B)
    C->>D: state ack 2: stored (18 B)
    C->>D: audit ack up to 1 (18 B)
    O->>C: agent: replace debug
    C->>D: change debug n=2 expect n=0 e=1: level=4 (65 B)
    D->>C: state, report 3: debug n=2 e=0 content 135c (applied) (116 B)
    Note over C: debug: ok
    C->>D: state ack 3: stored (18 B)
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
    D->>C: state, report 1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: state ack 1: stored (18 B)
    Note over D: disconnected
    O->>C: operator: wants debug level: 4
    Note over D: offline: the change is lost
    Note over D: connected
    D->>C: state, report 2, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    C->>D: state ack 2: stored (18 B)
    C->>D: change debug n=2 expect n=0 e=0: level=4 (65 B)
    D->>C: state, report 3: debug n=2 e=0 content 135c (applied) (116 B)
    Note over C: debug: ok
    C->>D: state ack 3: stored (18 B)
```

## Resend and edit back

ABA: a change is sent again while its first copy is still on its way; the first is applied, a technician edits back to the old value, and the second copy is refused, since it expects the counts from before the first.

```mermaid
sequenceDiagram
    participant T as Technician
    participant D as Device
    participant C as Cloud
    participant O as Operator or agent
    Note over D: connected
    D->>C: state, report 1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: state ack 1: stored (18 B)
    Note over D: disconnected
    O->>C: operator: wants debug level: 4
    Note over D: connected
    D->>C: state, report 2, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    C->>D: state ack 2: stored (18 B)
    T->>D: edit debug
    C->>D: change debug n=2 expect n=0 e=0: level=4 (65 B)
    D->>C: state, report 3: debug n=0 e=1 content f53f (93 B)
    Note over C: debug: conflict
    D->>C: audit: 1 events, 0 lost (119 B)
    D->>C: state, report 4: debug n=0 e=1 content f53f (refused) (116 B)
    C->>D: state ack 3: stored (18 B)
    C->>D: audit ack up to 1 (18 B)
    C->>D: state ack 4: stored (18 B)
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
    D->>C: state, report 1, full: debug n=0 e=0 content f53f / telemetry n=0 e=0 content 11b5 (173 B)
    Note over C: debug: ok
    Note over C: telemetry: ok
    C->>D: state ack 1: stored (18 B)
    T->>D: edit telemetry
    D->>C: state, report 2: telemetry n=0 e=1 content 371c (97 B)
    Note over C: telemetry: fetching
    D->>C: audit: 1 events, 0 lost (123 B)
    C->>D: state ack 2: stored (18 B)
    C->>D: fetch telemetry 371c (48 B)
    C->>D: audit ack up to 1 (18 B)
    D->>C: content telemetry (67 B)
    Note over C: telemetry: drifted
    Note over D: restart
    Note over D: firmware: telemetry schema 1 to 3
    Note over D: connected
    D->>C: state, report 3, full: debug n=0 e=0 content f53f / telemetry n=0 e=1 content e844 base in schema 1 from schema 1 (212 B)
    C->>D: state ack 3: stored (18 B)
    O->>C: agent: revert telemetry
    C->>D: change telemetry n=1 expect n=0 e=1: enabled=True, interval_ms=60000 (87 B)
    D->>C: state, report 4: telemetry n=1 e=0 content 68f3 (applied) (120 B)
    Note over C: telemetry: ok
    C->>D: state ack 4: stored (18 B)
```

