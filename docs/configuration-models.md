# Two configuration models, side by side

For students of IoT architecture. The client has two ways for the cloud
to configure a device, and both are built, tested and runnable:

- **The reconciled model**, the default, which devices deploy
  ([config-reconciliation.md](config-reconciliation.md), RCN-1 to RCN-21).
- **The simple model**, kept for teaching, and not deployed
  ([config-simple.md](config-simple.md), CFG-1 to CFG-10).

They answer the same question, "how does the device get the
configuration the cloud wants, and how does the cloud know it has it?",
in two ways, at two costs. This page sets them side by side. Both share
everything else: the identity, the registration, the gate that keeps a
device quiet until the cloud has stored its registration, and the rule
that the cloud is authoritative, with capabilities off until it enables
them (CFG-10, RCN-21).

## 1. Run both

```sh
scripts/tour.sh            # the reconciled model
scripts/tour.sh --simple   # the simple model
```

Each runs the same day of a device's life ([quick-start.md](quick-start.md)):
it registers, the cloud turns its telemetry on, then changes the
interval, and sends a command. Run one, keep `build/tour/timeline.txt`,
run the other, and compare the timelines line by line.

## 2. The same task in each: a new telemetry interval

**Simple.** The cloud sends the whole domain with a new version, and the
device acknowledges it:

```
cloud  → c2d/SN-0001/config/telemetry       {"v":1,"version":"2","settings":{"enabled":true,"interval_s":2}}
device → d2c/SN-0001/config/telemetry/ack   {"v":1,"version":"2","result":"applied"}
```

The cloud now believes the device has version `"2"`. It knows the name of
what it sent, and that the device said yes.

**Reconciled.** The cloud sends a change, naming the state it expects
the device to be in; the device applies it only from that state, and
reports its new state, which the cloud stores and acknowledges:

```
cloud  → c2d/SN-0001/cfg/change     domain telemetry, n 2, expect [1, 0], content {enabled: true, interval_s: 2}
device → d2c/SN-0001/cfg/state      telemetry: schema 1, n 2, e 0, content <its hash>
cloud  → c2d/SN-0001/cfg/state/ack  seq
```

The cloud now knows the hash of the content the device has, and compares
it with the hash of what it wants. Had the device been in another state,
it would have refused the change and reported that state instead, and
the cloud would have decided again.

## 3. A task only one can do: a local edit

A technician in a plant calibrates a sensor on the device itself.

**Simple:** there is nowhere for the change to go. The device would hold
settings the cloud doesn't know of, under a version that says otherwise,
and the next time the cloud sent the domain the edit would be lost
without a trace. The simple model has no local edits.

**Reconciled:** the technician's tool calls `iotc_recon_local_edit()`
with a licence the device verifies (design, 2.8). The domain's `e` count
becomes 1, the device reports its new state and sends an audit event
saying who changed what and why. The cloud sees that the domain has
**drifted**, and its configuration management agent, a person or a rule,
decides: adopt the edit, revert it, or replace it (design, 2.6). A
change the cloud sends meanwhile, still expecting `e` 0, is refused: a
conflict, never silently overwritten.

## 4. What each costs on a device

Measured on a Cortex-M4 at `-Os`, MQTT 5 and TLS 1.2 (`scripts/size.sh
tls12+recon tls12+reg`), with the reference application's one domain,
on 2026-12-16:

| | Simple | Reconciled |
|---|---|---|
| The model's code | 4,762 B | 11,620 B |
| With registration, the JSON code they use, and the application's domain | 11,711 B | 18,176 B |
| Their state in RAM, registration's included | 2,904 B | 4,948 B |
| What it keeps in storage | each domain's JSON and version, but `debug` | each domain's content and counts, the report's numbers and the storage's life, and the local edits' audit events |

The whole client is about 91 KB of code on the same build, so the
difference between the models is some 7 % of it. The reconciled model's
CBOR reader and writer are its own; its hashing is Mbed TLS's SHA-256,
which TLS needs anyway.

**Messages**, from the tours (payload bytes, without MQTT's header and
topic):

| | Simple | Reconciled |
|---|---|---|
| A change applied | 104 B: the domain, 64, and its acknowledgement, 40 | 178 B: the change, 73, the report, 82, and its acknowledgement, 23 |
| At each connection, beyond the registration | nothing, unless a version differs | a full report, 179 B for three domains, and its acknowledgement, 23 |
| The registration's `config` | each domain's version | the model and the build's limits |

The reconciled model sends a little more on every connection; in return
the cloud learns at once what each domain holds, not only what it last
sent.

## 5. Where the simple model stops

- **No local edits,** so no technician's change, calibration or
  workaround on site can be accounted for (section 3).
- **A version is a name, not the content.** The cloud trusts that a
  version string means what it meant when it sent it. A restored cloud
  database, a second cloud, or a device that had its storage replaced
  can disagree with the device unseen. A content's hash can't, and the
  reconciled model's report says when the device's storage is new: a
  wiped or reset device reports a new life, and the cloud configures it
  again (design, 2.3).
- **An acknowledgement, not a state.** The cloud learns that a domain was
  applied, but a lost acknowledgement leaves it guessing, and it resends
  the whole domain. The reconciled model judges by the state the device
  reports, so a lost message costs only a report.
- **No shared contents.** Every device's domain is sent whole. With
  hashes, a fleet's devices that share a content can be compared and
  updated as one.

Where the simple model is enough: a device nobody touches locally, with
small domains and one cloud. That is why it was the first design, and why
it is a good one to learn first.

## 6. Where to read on

| To | Read |
|---|---|
| The reasons behind the simple model | [client-plan.md](client-plan.md), sections 4 to 6 |
| The reconciled model's design, and why | [config-reconciliation.md](config-reconciliation.md) |
| The proof of concept that tried it, with chaos and power cuts | [poc/config-reconciliation/](../poc/config-reconciliation/README.md) |
| How the client was changed to make it the default | [api-design.md](api-design.md), section 25 |
| The messages | [asyncapi-simple.yaml](../api/asyncapi-simple.yaml), [asyncapi-recon.yaml](../api/asyncapi-recon.yaml) |
