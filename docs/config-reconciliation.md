# Configuration reconciliation: the design

**Status:** started as a draft on 2026-12-13; decided by the owner on
2026-12-14 (requirements, section 4.12), built as the client's
`src/recon/` module, and since 2026-12-15 the default configuration
model (api-design.md, sections 23 and 25). Its contract is
[asyncapi-recon.yaml](../api/asyncapi-recon.yaml). The text below is the
design as it was decided; where the built module settled a detail, the
requirements and api-design.md say so.

## 1. Why

The client's configuration model (CFG-10, [client-plan.md](client-plan.md),
section 6) is simple: the cloud is authoritative. Capabilities are off until
the cloud enables them, the device keeps what it was given, and nothing on
the device changes the configuration.

Some products need more. A technician calibrates a sensor by hand in a
plant; an automatic configuration pipeline has a gap that someone works
around on site. These **local edits** are legitimate, but they take the
device out of the cloud's control. The cloud must learn about them, and
someone must bring the device back under automatic configuration.

This draft is a second, separate model: a protocol of its own on top of
MQTT, beside the simple model's, not an extension of its JSON registration.
It covers every domain, the parameter domains (`mqtt`, `debug`) too. (The
draft kept the simple model as the default; the owner later made this
one the default, and kept the simple one for teaching:
[configuration-models.md](configuration-models.md).)

## 2. The model

### 2.1 Each domain's state

For each configuration domain, the device keeps and reports:

| Field | Meaning |
|---|---|
| `schema` | The domain's schema version, such as `2`. The cloud provides the schemas, so a version is enough. |
| `content` | The hash of the domain's current content. |
| `n` | The number of the last change from the cloud that the device applied: the cloud's count. |
| `e` | The local edits since then: the technician's count, back to 0 at each change from the cloud. |

The **base** is the content the cloud, or the factory system, last
delivered: change `n`'s content, or at `n = 0` what the factory wrote. The
device doesn't keep it or report it: **the cloud keeps it**, as its record
of each change it sent and the factory's record of each device.

- `e == 0`: no local edits; the content is the base.
- `e > 0`: local edits on top of the base, **even if they brought the content
  back to the base's bytes**. The content alone can't say whether someone
  acted: a content can come back, a count can't.
- The two counts are a version vector of the domain's two writers, the
  cloud and the technician. They say which version a device has; the
  hashes say what is in it, for grouping and fetching.
- **The base always exists.** A new device's base is what it was given at
  manufacture, or the empty domain (2.4), and the factory system tells the
  cloud which, per serial number. A factory reset returns to it.
- **The cloud keeps the factory's base** for as long as it keeps the
  device, though it may drop the records of changes older than the
  device's `n`. A device whose storage was reset, replaced, or lost a
  domain's record is back at `n = 0` with the factory's content: in step
  with the cloud, which configures it again as a new device. Decided by
  the owner on 2026-12-15, when the system tests found that a device back
  at 0 met a cloud that had dropped that record, and waited for an
  operator.
- **The cloud checks its record** against what the device says, twice:
  with `e == 0`, the content must be the base; and the audit event of the
  first edit on change `n` (2.3) has the base as its content before. A
  record the device contradicts, or none at all, is an **unknown base**
  (2.7).
- The cloud identifies a configuration by the pair (`schema`, `content`):
  the same bytes may mean different things under two schema versions.

The cloud keeps a third version of each domain, its **desired** one: what
an operator or a pipeline wants the device to have.

- **Drift** is `e > 0`: the device has local edits (2.6).
- **A change to send** is desired ≠ content, on a domain that hasn't
  drifted. A change for a drifted domain waits until the agent resolves
  the drift, so a change to the whole fleet skips drifted devices until
  then.

(Found by the PoC, phase 1: [poc/config-reconciliation](../poc/config-reconciliation/README.md).)

### 2.2 Deterministic content: CBOR

The cloud must see when several devices have the same configuration, so the
same configuration must give the same hash, whoever wrote it. The content is
**deterministically encoded CBOR** (RFC 8949, section 4.2), and the hash is
SHA-256 over those bytes, cut to its first **128 bits**.

- **The device checks the encoding, but doesn't produce it.** The cloud and
  the technician's tool write deterministic CBOR. The device checks it in
  one pass, refuses anything else, and hashes the bytes as they are. The
  device needs a CBOR decoder and SHA-256, but no encoder for the content.
- CBOR is compact and has small decoders for microcontrollers. Its bytes
  aren't readable by hand, but people can read them through tooling, such
  as CBOR's diagnostic notation (RFC 8949, section 8). This kind of system
  needs good tooling anyway.
- **Integers only**, at first: a value with a fraction, such as a
  calibration's, is fixed-point, in a unit the schema names (millidegrees,
  for example). Floats can come later, with deterministic CBOR's shortest
  form.
- **Large domains are positional.** Text keys are most of a large
  domain's bytes: a 64-channel calibration is 1,826 B with text keys, and
  674 B with each channel as an array, `[ch, offset, gain, tc]` (the PoC,
  phase 3). The schema of a large domain uses arrays or integer keys, and
  the tooling shows their names.
- **Limits:** a device has at most a fixed number of domains, and a
  domain's content has a fixed largest size, so it always fits one message
  and is never split. Both are the integrator's, set at build time, and
  announced by the device (2.11): devices differ too much for one figure.
  A component whose configuration is larger owns several domains.
- **128 bits is enough to identify configurations**, but not against an
  attacker who can author configurations: finding two with the same 128-bit
  hash takes about 2^64 SHA-256 operations, which a well-funded attacker
  can afford. The integrator's guide must warn about it: where a collision
  would be critical, the product uses the full 256 bits. The length is the
  product's choice, and the protocol carries both: a 16-byte hash is the
  truncated SHA-256, a 32-byte one the full.
- **Shared domains and per-device domains** are kept apart in the schemas.
  A shared domain, such as the telemetry settings or the forwarder's rules,
  can be the same on many devices, so grouping devices by hash is useful
  for it. A per-device domain, such as a sensor's calibration, is unique to
  its device by nature: its hash only tells the cloud whether it has the
  current content.

### 2.3 Every change reported: state and events apart

- **The state** is the latest content of each domain: `schema`, `content`,
  `n` and `e`. It is reported in full at each connection, and for
  a domain after each of its changes. Only the latest state matters, so
  changes made while offline are reported once, as one state.
- **Reports are numbered**, and the numbers rise across restarts. The
  cloud applies a domain's entry only if its number is newer than the
  last it applied for that domain: MQTT may deliver a late copy of an old
  report after a newer one, which would otherwise set the cloud's view back
  in time.
- **A report's number is a block and a count:** block × 65,536 + count.
  The block is kept in storage: the device takes the next one at each
  start, and when a block's 65,535 numbers run out. The count is in RAM.
  So storage is written once a start, not once a report, which matters
  for flash while the device resends. The number is one integer on the
  wire, 5 bytes in CBOR.
- **The numbers rise within one life of the device's storage.** Storage
  can be lost: a factory reset, a new flash, a damaged record of the
  counters. The numbers start again, so the cloud would take every new
  report for a late copy of an old one. So the device takes a random
  32-bit **life**, not 0, whenever it starts without its counters, keeps
  it with them, and sends it in every report and audit message (10 bytes
  in CBOR). The cloud acknowledges with the life too, and the device
  ignores an acknowledgement of another. At a new life the cloud starts
  the device's numbers again; a message of a life it has seen before is a
  late copy, and changes nothing. Random, because a count would be lost
  with the storage it counts. Decided by the owner on 2026-12-15, when the
  system tests found that a wiped device was never configured again.
- **Every message is QoS 0, acknowledged by the application**, as in the
  simple model's registration. The cloud handles a report in four steps:
  it receives it, records it in its database, sees the write succeed, and
  only then acknowledges it, with the report's number. What the report
  leads to, such as a fetch or a change, follows the acknowledgement. A
  report recorded already, or older than one recorded, is acknowledged
  again, and changes nothing.
- **The device resends what the domains have now.** It keeps, for each
  domain, the number of the last report that carried it, until that
  report is acknowledged; an acknowledgement of an older report clears
  nothing. By a timer, it sends the waiting domains' current state in a
  new report, or a new full report if the full one waits. It keeps no
  copy of a report sent: the latest state is all the cloud uses. A
  report that rejected a change (2.5) may be lost this way; the cloud
  then resends the change, and the device rejects it again. Nothing is queued for a device that is
  away: its full report at its return shows what it missed.
- **The audit trail** is a separate queue of events on the device, one for
  each local edit: the domain, its schema, the counts `n` and `e` after
  the edit, the hashes before and after, the time, the technician's
  licence ID as the device verified it, and the edit's reason code, if the
  technician's tool gave one (2.11). The events are sent reliably and in
  order: a message holds the oldest events that fit one packet, and the
  next goes once the cloud has acknowledged them. The licence ID identifies
  the technician only through the licensing server's database.
- **The audit queue's length is the integrator's** (2.11): hundreds of
  events on a large Linux device, a few on a small one, or none. Without a
  queue, the device still counts its local edits in `e`, so drift is still
  seen, but not who made an edit or when; and the cloud checks its record
  of the base only by the content (2.1).
- **The audit queue is kept across a restart**, in the device's storage:
  the audit is as important as the state.
- **The audit queue is circular.** When it is full while offline, the
  newest event overwrites the oldest. The device counts what it
  overwrote, and reports the count with the next events, so the cloud
  knows its trail has a gap. The state is never lost this way: only the
  history of how the device got there.

When the cloud doesn't recognise a content hash, it asks the device for the
domain's content, and stores it. A device asked for a content it no longer
has answers with its current state: a newer report was lost.

### 2.4 A device without configuration

The factory doesn't have to write a configuration. Default profiles are
created in the cloud for each product, and the factory may write some of
them into the device at manufacture. A domain the factory left out has the
**empty domain** as its content and base: an empty CBOR map, whose hash is
a constant everyone knows. A device reporting it says it has no
configuration for that domain, and the cloud writes one, as any change
(2.5). So the base always exists, even then: a domain the factory system
reports nothing for has the empty domain as its base.

### 2.5 Changes from the cloud, and conflicts

The cloud numbers its changes, per device and domain, and sends a domain's
new content with `expect`: the counts `[n, e]` it believes the device has.

- **They match:** the device applies the change. `n` becomes the change's
  number, and `e` 0; the cloud records the change's content as the base of
  `n`.
- **They don't:** the device refuses, keeps what it has, and reports its
  state. The device never decides between its own content and the cloud's.
- **The change itself is wrong:** a content not valid in its schema, or a
  rebase (2.6) whose hash isn't the device's content. The device rejects
  it, and its report says so, with `rejected` and the change's number: the
  state can't show it, and without it the cloud would resend the change
  forever. The cloud stops, drops it as its desired version, and the
  domain waits for the agent: the cloud's tooling sent a bad change.
- **The change can't be kept:** the client's `mqtt` content keeps the
  device from being answered (api-design.md, section 30). New content
  from the cloud is on trial until a connection with it has its
  registration answered; after so many failures the device takes the
  change back, to the state before it, or, from content that had passed,
  to the domain's initial content at `n` 0. The domain's entry names the
  change as `rejected` in every report until the next change is applied,
  as the device was offline when it fell back. The cloud treats it as a
  change rejected for itself, whatever it had recorded since. The
  device's own content, at `n` 0 or with local edits, is never taken
  back: the factory's, or a technician's on site.
- **There are too many:** the device takes 20 changes of a domain at
  once, and then one each 10 minutes, as each wears its flash. It drops
  one too many without an answer, as if it had been lost. The cloud sends
  it again, and once there is room the device takes it. A change to the empty map is
  always taken. The health report says so, with the problem
  `config_waits` (CMD-4; api-design.md, section 62).

**The cloud judges by the state, not by the device's answer**, which may
be lost, as may the change itself. What the device reports decides:

- `n` is the change's number: applied.
- The counts are still those the change expected, in the change's
  schema: on its way. While the device is connected, the cloud resends
  the change as it was, by a timer; the device answers a copy of a change
  it has applied with its state again, not a refusal. If the report is a
  connection's full one, the change is taken as lost and sent anew; a late
  first copy is then refused, its counts being out of date. A report in
  another schema, after a firmware update, makes the change void, and the
  cloud decides again.
- Anything else: the cloud decides again from that state. If the device
  has local edits, the change met a technician's: a **conflict**, which
  waits for the configuration management agent, a person or an automatic
  system.

A conflict signals a communication mishap, but not a rare one: it happens
whenever the cloud and a technician change the same domain during one
offline period of the device.

**A domain's record is written at once.** The content, `n` and `e` change
together, so the device's storage must write them atomically:
a restart between two writes would leave a state that never was.

(Found by the PoC, phase 2, and with QoS 0: [poc/config-reconciliation](../poc/config-reconciliation/README.md).)

A local edit writes two records, its audit event and its domain: **the
event first**. Power failing between the two leaves an event newer than
the domain's last edit, whose number the domain's record keeps; at the
next start the device marks that event void, as its edit never
happened. The other order would leave an edit without an event, which
the audit couldn't account for. (Tried by the C spike, with power
failing at every write: the PoC's README, "The C spike's storage, in
records".)

**Every record carries a CRC-32**, over the record as written, its
content too, and a start checks each record before it trusts it: the
CRC, the fields' limits, and for a domain that its content is
deterministic CBOR with the hash its header names. Flash can flip a bit
in a record that is otherwise whole, which an atomic write doesn't
prevent, and neither the Linux store nor LittleFS's file data is
checked for it. A damaged record is treated as missing: a domain starts
again from its initial content and the cloud sends it again, damaged
counters start a new life, and an audit event damaged, or of a domain
damaged, is counted among the lost, so the audit still accounts for it.
The start logs how many it found (`recon.started`, `damaged`).

**Storage that refuses the start's writes,** full or failing, doesn't
stop the device: it must stay in reach for the repair. It starts with the
contents storage has, or the initial ones, connects and registers. It
sends no report, as a number not kept would be used again after a
restart, and the cloud would drop the new report as a late copy; it takes
no change or local edit, as it couldn't keep one. It tries the start
again, and once storage takes it, sends its full report under the stored
life (api-design.md, section 37). (Records with a CRC: found by
the fuzz target `fuzz_recon`, with bits flipped in storage, after
0.2.0: api-design.md, section 26.)

### 2.6 Drift and its resolution

A domain with local edits (`e > 0`) has **drifted**. The cloud marks it,
and the configuration management agent resolves it in one of three ways:

- **Adopt:** the local content becomes a cloud-managed version. The cloud
  sends a **rebase**: the change's number and the content's hash, not the
  content, which the device has. The device checks that the hash is its
  content's, and `expect` as for any change; the cloud records the content
  as the base of the rebase's `n`. For a large domain, such as a
  calibration, this saves sending its bytes back (the PoC, phase 3: 73 B in
  place of 980 B, 93 % less; 61 B with the cleaned-up messages).
- **Revert:** the local edits are discarded, and the device gets what the
  cloud wants now: its desired version. That is the base only if nothing
  was desired since; a change to the whole fleet, which skipped the
  drifted device, reaches it this way. A revert needs no base, so it also
  resolves a base the cloud doesn't know.
- **Replace:** the cloud sends a new version that includes the fix.

The agent can be a person, or an automatic system with rules: in the PoC,
a technician's calibration is adopted, other drift reverted, and a
conflict given the desired version.

### 2.7 Firmware updates and schema versions

- **A backward-compatible schema** keeps the content as it is: the device
  reports the new schema version with the same content.
- **An incompatible schema:** the new firmware converts the content, and
  the device reports the converted domain once, as part of the firmware
  update's flow, which must handle configuration anyway. This is one
  message per device and domain, and it isn't drift: the report has
  `from`, the schema and content hash before the conversion. The cloud
  converts its own copy of that content, and its desired version, and
  gets the same bytes: it knows the new content without asking for it.
  Every incompatible schema change comes with a conversion that the
  firmware and the cloud both run, and that gives the same bytes on both.
- **The base follows by conversion.** The cloud's record of change `n` is
  in the schema the change was sent in; when the device's domain is in a
  newer one, the cloud converts the record, as the device converted its
  content. With or without local edits, the counts stay as they were.
- **A base the cloud doesn't know** can still happen: a factory system out
  of step with the cloud, a cloud database restored from an old backup, a
  device moved between cloud instances, a device's storage copied from
  another. The cloud has no record of `n`, or the device contradicts it
  (2.1), and marks the domain for the configuration management agent. A
  wrong record does no harm to the device: no change depends on the base.
  Revert sends the desired version, adopt the device's own hash.

### 2.8 Local edits: the technician's licence

A local edit needs a licence that the device verifies, without the cloud.
A licence is for one device, at first, and lists the domains it allows to
be edited:

- The licensing server signs the technician's licence. The device holds the
  licensing server's public key and verifies the signature offline, so an
  edit works in a plant without connectivity. Only getting a new licence
  needs the licensing server.
- **The licence's format is the integrator's.** The client defines only
  the verifier it calls: given the licence, the device's serial number,
  the domain and the time, the verifier says yes or no, and gives the
  licence ID that the audit event keeps, as UTF-8 text up to a length
  set at build time; the device refuses an edit whose ID is longer or
  isn't text, which the audit couldn't send. The protocol never reads a
  licence. The client's
  example is the PoC's: signed with ECDSA P-256, which a device that
  speaks TLS has already, for one device, listing the domains it allows,
  short-lived.
- **Revocation can't be relied on** offline. Licences are short-lived
  instead.
- **Their expiry needs a time the device can trust.** Some important devices
  may need secure time; at the least, a device's clock must never go back
  past the last time it trusted.

### 2.9 No secrets, no personal data

**Configuration holds no secrets and no personal data.** Its content is
hashed, uploaded, stored, and compared across the fleet. A hash of a
low-entropy secret, such as a PIN, is found by trying every value. Systems
built on this model use certificates and signed licences instead. Legacy
systems may be tempted to put a PIN in their configuration, so the
integrator's guide must warn against it.

### 2.10 Domains are independent

A change to one domain never needs a change to another to be applied with
it. A product whose domains depend on each other isn't covered, at first.

### 2.11 What the integrator chooses

The protocol is the same on every device; its sizes and policies are the
integrator's, set at build time, as the client's other limits are.
Devices and clouds differ too much for one figure: a FreeRTOS sensor and
a Linux controller with gigabytes of storage.

| Choice | What it sets |
|---|---|
| Domains | The most a device has |
| Domain size | The largest content of one domain, at most what fits one message |
| Local edits | Allowed or not |
| Audit queue | Its length in events, 0 for none |
| Licence verifier | The integrator's function, and the licence ID's largest length |
| Reason codes | Passed through or not; their meaning is the product's |
| Changes at once, and the time to the next | How often each domain may be changed: 20, and 10 minutes (CMD-4). Not announced: tell the cloud if yours differ |

- **The device announces its choices** in the registration's `config`
  section (REG-10), at each connection; registration is an optional
  module (REG-1), and a product without it must tell its cloud in its own
  exchange. The cloud checks a change against
  them before it sends it, rather than learn of a limit from a refusal,
  and it knows not to expect events from a device without an audit queue.
- **The announcement carries the state's digest,** `state`: the first 16
  bytes of the SHA-256 of the deterministic CBOR map of each domain's
  name to its schema and content hash. The cloud compares it with the
  same over what it intends, and holds the device until the full report
  has put it right (REG-13; api-design.md, 29.3).
- **A change larger than the device takes** is refused to the operator at
  once. One desired before the cloud knew the device's limits, such as a
  profile set before its first connection, isn't sent: the domain is
  **over limit**, and waits for the configuration management agent to
  replace it with a content that fits.
- **A device without local edits** is the smallest: no licence
  verification, no audit queue, no signature check. It refuses every local edit,
  so `e` stays 0 and it never drifts; it keeps the rest of the model:
  contents by hash, the counts, conversions, and changes that expect a
  state. The cloud learns of a change the device missed, and groups its
  devices by content.
- **The reason code is passed through, never read.** The technician's
  tool may give an integer with an edit; the device keeps it in the audit
  event and sends it as it is. The client defines no codes. Its example
  suggests a few, such as commissioning, repair, recalibration and
  troubleshooting, for a review of drift to tell an expected edit from an
  unexplained one. A product that sees no value in it never sends it.

## 3. A first sketch of the messages

The contract is now `api/asyncapi-recon.yaml`, with the schemas in
`api/schemas/recon/`; this section is the sketch it was written from.

**The topic says who and what; the payload has the rest.** The device's
serial number is in the topic, where the broker's policy checks it, never
in the payload. The message's type is the topic's last part, and the
payload doesn't repeat it. Every payload starts with `v`, the protocol's
version. Provisional topics, beside the simple model's:

| Topic | Message | Sent |
|---|---|---|
| `d2c/{serial}/cfg/state` | The device's state report | At each connection, after every change, and again until acknowledged |
| `c2d/{serial}/cfg/state/ack` | Its acknowledgement | Once the report is stored |
| `d2c/{serial}/cfg/audit` | Audit events | After local edits, and again until acknowledged |
| `c2d/{serial}/cfg/audit/ack` | Their acknowledgement | Once the events are stored |
| `c2d/{serial}/cfg/change` | A change, or a rebase | Again while the device is connected and hasn't reported it applied |
| `c2d/{serial}/cfg/fetch` | A request for a content | When the cloud has a hash but not its bytes, and again while the device is connected |
| `d2c/{serial}/cfg/content` | The content asked for | In answer to a fetch |

The domain stays in the payload, unlike the simple model's
`config/{domain}`: a report covers several domains, and one rule for every
message is simpler. Every message is at QoS 0; the acknowledgements, and
the reports that follow a change, do QoS 1's work in the application
(2.3).

In CBOR's diagnostic notation; the hashes are 16 bytes.

**`d2c/{serial}/cfg/state`**: the device's report of its state. Here, a
firmware update has just converted `telemetry`, which had local edits,
from schema 2 to 3:

```
{
  "v": 1, "seq": 196649, "full": true, "life": 2731499201,
  "domains": {
    "telemetry":   { "schema": 3, "content": h'…', "n": 7, "e": 1,
                     "from": { "schema": 2, "content": h'…' } },
    "calibration": { "schema": 1, "content": h'…', "n": 2, "e": 0 }
  }
}
```

`seq` 196649 is block 3, the device's third start in this life of its
storage, and count 41.

A report after a change has only the domain it changed, without `full`.
One answering a change the device rejected for itself names the change:

```
{ "v": 1, "seq": 196650, "life": 2731499201, "domains": { "telemetry": { … } }, "rejected": 8 }
```

**`c2d/{serial}/cfg/state/ack`**: once the report is stored (23 B):

```
{ "v": 1, "seq": 196649, "life": 2731499201 }
```

**`d2c/{serial}/cfg/audit`**: the events not yet acknowledged, and how
many the device's queue has dropped:

```
{
  "v": 1, "life": 2731499201, "lost": 0,
  "events": [
    { "seq": 12, "domain": "calibration", "schema": 1, "n": 2, "e": 1,
      "before": h'…', "after": h'…',
      "at": 1797160000, "licence": "…", "reason": 3 }
  ]
}
```

`licence` is the ID the integrator's verifier gave, and `reason`, if the
tool gave one, the product's own code (2.11).

**`c2d/{serial}/cfg/audit/ack`**: the events up to `seq` are stored; the
device drops them from its queue:

```
{ "v": 1, "seq": 12, "life": 2731499201 }
```

**`c2d/{serial}/cfg/change`**: a change, identified by its domain and `n`
(74 B in the PoC):

```
{ "v": 1, "domain": "telemetry", "schema": 3, "n": 8, "expect": [7, 0], "content": <<…>> }
```

A rebase, to adopt the device's own content: as a change, with the
content's hash in place of its bytes (61 B):

```
{ "v": 1, "domain": "cal0", "schema": 1, "n": 3, "expect": [2, 1], "rebase": h'…' }
```

**`c2d/{serial}/cfg/fetch`**: the content of a hash the cloud hasn't
stored. A device whose content is no longer that hash answers with its
state instead:

```
{ "v": 1, "domain": "calibration", "hash": h'…' }
```

**`d2c/{serial}/cfg/content`**: the content asked for:

```
{ "v": 1, "domain": "calibration", "schema": 1, "content": <<…>> }
```

## 4. Open questions

1. **The topics and messages** of the protocol, in full, from the sketch
   in section 3. **The protocol's own are written** (2026-12-14):
   `api/asyncapi-recon.yaml` and `api/schemas/recon/`, every message
   checked against them in the system tests. The contents of the client's own domains
   are written too: `fwd`, `mqtt` and `debug`
   (`api/schemas/recon/domains/`). **Still open:** the domains of a
   large industrial example: the imagined
   wind farm the PoC now simulates (its README, "What the integrator
   chooses, and a wind farm"). Its domains are invented, not taken from
   a real turbine:
   - **Shared domains:** the grid code's settings, the same for every
     turbine in one country (979 B); the power curve, the same for one
     model (480 B); curtailment schedules for flicker, a site's bats and
     noise near houses (17 B to 26 B); yaw, icing and SCADA settings.
   - **Each turbine's own:** a calibration for each blade's pitch (33 B),
     and the condition monitoring's vibration sensors, 1,152 rows over
     five domains of up to 4 KB.
   - **What the hashes give:** 300 turbines hold 2 grid codes, 2 power
     curves and 3 curtailments. A grid code's revision is one content
     sent to the 200 turbines of one country. The cloud doesn't save
     much storage, as 91 % of a turbine's bytes are its own calibrations.
     A technician's repair of a sensor is drift on one domain: its
     3.5 KB go up once, and the adoption comes back as a 61 B rebase.
2. **The client's default limits:** the figures a build gets without
   choosing (2.11). The wind farm's two ends: a turbine's controller
   with 14 domains of up to 4 KB, a full report of 665 B and an audit
   queue of 500 events, 65 KB, three times its contents; and a met
   mast's sensor node without local edits, with 2 domains of under
   256 B, 60 B of storage and a full report of 115 B. The PoC's gateway
   defaults, 16 domains of 1 KB and 32 events, fit neither. The C spike
   gives the rest: what each setting costs in RAM and storage.
3. **Small devices:** what the model costs on a FreeRTOS target. The C
   spike of the device's side (the PoC's README, "The C spike") answers
   most of it, on a Cortex-M4 at `-Os`:
   - **code:** 4.5 KB to 6.4 KB, an optional module on its own line;
     1.8 KB less without local edits;
   - **crypto:** 657 B of glue: SHA-256 and ECDSA P-256 verification are
     Mbed TLS's, which TLS links already;
   - **stack:** 336 B in its deepest frame;
   - **storage:** the platform's, records each written whole: the
     counters, a domain's header and content, an audit event. RAM keeps
     only the headers, 104 B a domain: 1.7 KB for the gateway's
     defaults, 6.6 KB for the turbine, 472 B for the mast, beside the
     message buffer;
   - **behaviour:** the C device passes every test and randomised run of
     the PoC, in the simulation in place of the Python device, and the
     invariants hold with power failing at any write;
   - **on the target:** a FreeRTOS firmware in QEMU's mps2-an386
     replays 128,414 of those operations with the same messages,
     records and results, verifying each licence with its own Mbed TLS.
     Its stack is about 1.0 KB, and 1.6 KB with local edits, of which
     the P-256 verification takes about 600 B.

   - **in the client:** a module of its own, `iotc_recon`, on the
     module interface and the PAL's storage, after the registration
     module's gate; tested against the PoC's cloud over Mosquitto
     (the PoC's README, "The module inside the client").

   **Since:** storage on FreeRTOS, LittleFS on the board's flash, proven
   in QEMU with a power cut at every flash operation (api-design.md,
   section 24).

Decided by the owner on 2026-12-13, and written into section 2: integers
only at first; limits on the number of domains and on each one's size,
with large components owning several domains; 128-bit hashes by default,
256 where a collision would be critical, told apart by length, with a
warning; a circular audit queue, kept across a restart; domains
independent; licences for one device, listing the domains they allow; a
protocol of its own beside the simple model's, covering the parameter
domains too; default profiles in the cloud, written at manufacture or not
at all, and a device able to say it has no configuration; one report per
device after an incompatible schema change, with the cloud converting a
drifted domain's base; every message at QoS 0, acknowledged by the
application; the message type in the topic only, and the base kept by the
cloud alone.

Decided by the owner on 2026-12-14, and written into section 2.11: the
limits, the audit queue's length (0 too), and whether local edits are
allowed are the integrator's, set at build time and announced by the
device; a device without local edits is a mode of its own; the licence's
format is the integrator's, behind a verifier the client calls, with an
example on ECDSA P-256 (changed from Ed25519 for the C spike, which Mbed
TLS doesn't have); the reason code is passed through, its codes the
product's. The investigation goes on. The PoC has tried a device
without an audit queue, one without local edits, the announced limits
and the wind farm, and a C spike of the device's side, standalone at
first, then a module of the client (2026-12-14).

Decided by the owner on 2026-12-14, and written into section 2.3: the
device resends what the unacknowledged domains have now, in a new
report, and keeps no copies; report numbers are a block from storage,
taken at each start, and a count in RAM.
