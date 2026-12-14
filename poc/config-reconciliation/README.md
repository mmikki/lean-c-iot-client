# PoC: configuration reconciliation

Status, 2026-12-13: **phases 1 to 3 done**, their findings below, for the
owner's review.

The model this PoC checks is the draft in
[config-reconciliation.md](../../docs/config-reconciliation.md): a
second configuration model, separate from the client's, where local edits
are allowed and the cloud reconciles them. The draft isn't planned for
implementation. This PoC is to find out whether the model works in
practice, and what really matters in it, before its details are settled.

## 1. What it is for

To find the **big problems**: the ones that would change the model, not
the details that can change later. Its result is a findings section at
the end of this README, as in the other PoCs, and changes to the draft.

It is a simulation in Python, not an implementation: nothing in it is
meant to be reused in the client.

## 2. Questions to answer

1. **Does it converge?** After any mix of offline periods, lost,
   duplicated and reordered messages, local edits, changes from the cloud,
   restarts and firmware updates, does the cloud's view end up matching
   every device once the connection is back and the agent has resolved
   every conflict?
2. **Is a local edit ever lost silently?** Only the agent's explicit
   decision may undo one.
3. **Is the audit complete?** Every event arrives, or the cloud knows how
   many it missed.
4. **Is the content deterministic?** The same configuration gives the
   same bytes and hash, whether the cloud, the factory or the
   technician's tool encoded it. How much code does checking it take, as a
   first measure of the device's checker?
5. **What does a fleet cost?** Message sizes, messages per operation,
   storage per device, and how well the cloud can group devices by hash.
6. **Where does it break?** Which situations need the agent, how often
   they arise, and whether any of them has no good resolution.

## 3. What it simulates

All in one process, with a seeded random generator, so any failing run
can be replayed exactly:

| Part | What it does |
|---|---|
| **Cloud** | Its database: contents by (schema, hash), each device's view, default profiles per product, conflicts and drift. Schemas and their conversions. |
| **Agent** | The configuration management agent: resolves drift and conflicts by a policy (adopt, revert, replace), as a person or an automatic system would. |
| **Device** | Its storage: each domain's schema, content and counts `n` and `e`, the audit queue, the last trusted time. It checks deterministic CBOR, verifies licences, and applies a change only if its `expect` is the device's counts. It can restart at any step. |
| **Factory** | Writes a default profile, or nothing, and tells the cloud, or forgets to. |
| **Technician's tool** | Encodes an edit in deterministic CBOR, with a licence signed by the licensing server (ECDSA P-256), for one device and a list of domains, short-lived. |
| **Firmware update** | Moves a domain to a new schema, compatible or not, with a conversion that the device and the cloud both run. |
| **Transport** | Between the device and the cloud. Since the acknowledgements below, every message is QoS 0 and acknowledged by the application, as in the simple model: a message may be lost, nothing is queued for an offline device, a resend may arrive twice or late, and the cloud's database write may fail; a connection can drop at any point; a device can be offline for long. Faults are injected by the seed. (Phases 1 to 3 ran on QoS 1.) |

**The topics** are the design's provisional ones (its section 3), and
every message is QoS 0. The serial number is in the topic, the message's
type is its last part, and the payload has the rest, starting with `v`:

| Topic | Message | Resent |
|---|---|---|
| `d2c/{serial}/cfg/state` | The device's state report: a full one at each connection, then the domains that changed | By the device, with what the domains have now, in a new report, until acknowledged |
| `c2d/{serial}/cfg/state/ack` | The report is stored | No: a resent report is acknowledged again |
| `d2c/{serial}/cfg/audit` | The audit events, and how many were lost | By the device, while events wait |
| `c2d/{serial}/cfg/audit/ack` | The events up to a number are stored | No: as for the state |
| `c2d/{serial}/cfg/change` | A change, or a rebase | By the cloud, while the device is connected and hasn't reported it |
| `c2d/{serial}/cfg/fetch` | A request for a content the cloud doesn't have | As a change |
| `d2c/{serial}/cfg/content` | The content asked for | No: the fetch is resent |

The simulation carries the type and the encoded payload, and measures
the payload's size; [`diagrams.md`](diagrams.md) shows the topic and the
payload of each message.

The transport is simulated rather than a real broker, so that the runs are
deterministic and fast enough for thousands of devices. A real broker can
come later, if the findings call for it.

**The domains** are the client's own, `telemetry`, `fwd`, `mqtt` and
`debug`, then an imagined complex one: a multichannel sensor's
calibration, per device, large enough to need several domains.

**Deterministic CBOR** (RFC 8949, section 4.2.1) is the PoC's own small
encoder and checker: integers, strings, byte strings, booleans, arrays
and maps, with map keys in the bytewise order of their encoding. The
common Python library, cbor2, sorts keys in the older canonical order of
RFC 7049; the two orders differ only when a map mixes key types (finding
5).

## 4. The invariants

Checked after every run:

1. **Convergence:** once every device is back and every conflict
   resolved, each device's (schema, content, base) is the cloud's view of
   it, for every domain.
2. **No silent overwrite:** every local edit is in the device's content,
   or was adopted, reverted or replaced by a decision of the agent that
   the cloud recorded.
3. **The audit:** the events the cloud received, plus the gaps the
   devices counted, account for every local edit.
4. **The cloud has what it claims:** for every hash in its view, the
   cloud holds the content, or has marked the domain as unknown.
5. **Determinism:** every producer encodes the same configuration to the
   same bytes; the device refuses any other encoding.
6. **No edit without a licence:** every local edit was made with a valid
   licence for that device and domain, at a time the device trusted.

## 5. Phases

1. **The model, happy paths:** manufacture with and without a
   configuration (the empty domain); the state report; the cloud fetching
   content it doesn't know; a change with `if_match`; a local edit with a
   licence; drift adopted, reverted and replaced; a compatible and an
   incompatible firmware update.
2. **Faults:** edits while offline, and the cloud changing the same
   domain meanwhile; lost, duplicated and reordered messages; a restart
   in the middle of applying a change; the audit queue overflowing; a
   base the cloud doesn't know; an expired or wrong licence; the clock
   going back. Then **randomised runs**, mixing all of them by seed, with
   the invariants checked after each.
3. **The fleet and the complex domain:** thousands of devices through a
   firmware update and a fleet-wide change; the calibration over several
   domains, against the limits; the measurements of question 5.

At the end of each phase: its findings, here, and the owner's review
before the next.

## 6. Not in it

- The client's C code, and its cost on a device: the PoC gives only a
  first sign. A C spike measures it (the design's open question 3).
- A real MQTT broker. The topics and the messages are the design's
  first sketch, to be settled with the protocol (its open question 1).
- A cloud's database technology, its scale, and its user interface.
- Domains that depend on each other, and licences wider than one device
  (excluded by the draft, at first).

## 7. How it will run

```sh
scripts/podman.sh python3 -m pytest -q poc/config-reconciliation
scripts/podman.sh python3 poc/config-reconciliation/measure.py
scripts/podman.sh python3 poc/config-reconciliation/chaos.py --runs 1000
scripts/podman.sh python3 poc/config-reconciliation/fleet.py --devices 10000
scripts/podman.sh python3 poc/config-reconciliation/windfarm.py
scripts/podman.sh env RECON_DEVICE=c python3 -m pytest -q poc/config-reconciliation   # on the C device
scripts/podman.sh env RECON_DEVICE=c python3 poc/config-reconciliation/chaos.py --runs 2000
scripts/podman.sh poc/config-reconciliation/c/size.sh
scripts/podman.sh poc/config-reconciliation/fw/run.sh   # the C device on FreeRTOS in QEMU, about 7 minutes
scripts/podman.sh sh -c 'python3 poc/config-reconciliation/diagrams.py > poc/config-reconciliation/diagrams.md'
scripts/podman.sh sh -c 'python3 poc/config-reconciliation/diagrams.py --html build/diagrams'
```

| File | What it is |
|---|---|
| [`dcbor.py`](dcbor.py) | Deterministic CBOR: the encoder, and the checker the device runs |
| [`recon.py`](recon.py) | Hashes, the domains' schemas with their conversions, licences |
| [`device.py`](device.py) | The device: storage, reports, local edits, changes with `expect`, firmware updates |
| [`cloud.py`](cloud.py) | The cloud: contents, views, desired versions, statuses, the agent's decisions |
| [`sim.py`](sim.py) | The world: factory, technician's tool, transport, and the invariants |
| [`test_dcbor.py`](test_dcbor.py), [`test_phase1.py`](test_phase1.py) | The checker's tests, and phase 1's paths |
| [`measure.py`](measure.py) | Phase 1's message sizes |
| [`chaos.py`](chaos.py) | Phase 2's randomised runs: operations under faults, then healing, then the invariants |
| [`test_phase2.py`](test_phase2.py) | A test for each of phase 2's fixes, and 300 randomised runs |
| [`fleet.py`](fleet.py) | Phase 3: a fleet through its life, with each device's calibration, and its costs |
| [`test_phase3.py`](test_phase3.py) | A small fleet through the same life, and the calibration's split |
| [`diagrams.py`](diagrams.py), [`diagrams.md`](diagrams.md) | Sequence diagrams of the model's main situations, from the simulation's own messages |
| [`test_rebase.py`](test_rebase.py) | The rebase: adopting with the hash, a wrong hash, a rebase meeting a new edit, a large domain |
| [`test_acks.py`](test_acks.py) | Acknowledgements at QoS 0: lost reports and changes resent, a failed database write, a report recorded twice, a stale fetch, a rejected change, contradicted and missing records |
| [`test_limits.py`](test_limits.py) | What the integrator chooses: the limits announced and checked, a device without local edits, one without an audit queue, the audit in batches, the licence verifier, the reason code |
| [`windfarm.py`](windfarm.py), [`test_windfarm.py`](test_windfarm.py) | An imagined wind farm: turbines with large calibrations, and met masts without local edits |
| [`c/`](c/) | What only the PoC uses of the C device: [`recon_test.c`](c/recon_test.c) for `ctypes`, the PSA checks, and [`size.sh`](c/size.sh). The device itself is now the client's: [`src/recon/`](../../src/recon/) and [`include/iotc/recon/`](../../include/iotc/recon/) |
| [`cdevice.py`](cdevice.py) | The C device in the simulation, through `ctypes`, with `RECON_DEVICE=c` |
| [`test_c_cbor.py`](test_c_cbor.py), [`test_c_psa.py`](test_c_psa.py) | The C checker against Python's; the C hash and licence verifier against Python's |
| [`fw/`](fw/) | The C device on FreeRTOS in QEMU's mps2-an386: [`record.py`](fw/record.py) records what it was given and did in the simulation, [`replay.c`](fw/replay.c) gives a firmware the same and compares, [`run.sh`](fw/run.sh) runs it all |
| [`test_c_storage.py`](test_c_storage.py) | The C device's storage: power failing at every write of a scenario, a write storage refuses, report blocks across restarts |

Python 3 with pytest, and the `cryptography` package for the licences'
signatures. Nothing else.

## Findings

### Phase 1: the happy paths (2026-12-13)

57 tests pass: the checker's 39, and phase 1's 18 paths with the
invariants checked after each. The model works on the happy paths. What
it showed:

1. **The cloud needs three versions per domain, not two.** The device
   has its *content* and its *base*; the cloud also keeps its *desired*
   version, what an operator or a pipeline wants. Drift is content ≠
   base; a change to send is desired ≠ content on a domain that hasn't
   drifted. A change for a drifted domain waits: fleet-wide changes skip
   drifted devices until the agent resolves them. The draft should name
   the three.

2. **The base needs its own schema version.** After an incompatible
   schema change, a device with local edits can convert its content, but
   not its base, whose bytes it doesn't have. So `base` is a pair,
   `[schema, hash]`, and may lag behind the content's schema until the
   next change from the cloud; the cloud converts the base to compare.
   Without local edits the device moves the base itself, since content
   and base are the same bytes.

3. **An unknown base matters only under local edits.** Without them,
   the content's bytes are the base's: the cloud fetches the unknown
   content, and so learns the base. The draft's "base the cloud doesn't
   know" is a conflict only for a drifted domain. **A question for the
   owner:** a device whose undrifted base the cloud never delivered (a
   factory out of step) is then reconciled like any other, and its
   desired version overwrites what the factory wrote. Should the cloud
   flag it to the agent instead, as a sign of a broken factory flow?

4. **A conversion costs no fetch.** The device reports a converted domain
   with `from`: its schema and content hash before. The cloud converts
   its copy of that content, and its desired version, and gets the same
   bytes, so it knows the new content without asking. This rests on the
   conversion being deterministic on both sides, which deterministic
   encoding gives.

5. **Deterministic CBOR is simpler than feared.** With text keys only,
   RFC 8949's bytewise key order and RFC 7049's length-first order are
   the same, so common libraries, cbor2's canonical mode among them,
   produce it. The model can require text keys only (or integer keys
   only), and the device's checker is then 62 lines of Python: shortest
   arguments, keys ascending, no floats, tags or indefinite lengths, and
   a depth limit.

6. **A conflict arises in a normal situation.** With MQTT's persistent
   sessions, a change sent while the device is offline waits for it. If
   a technician edits the same domain meanwhile, the change arrives
   stale and is refused (`if_match`): a conflict for the agent. Nothing
   is lost, but it isn't a rare mishap: it happens whenever the cloud and
   a technician touch the same domain during one offline period. Phase 2
   measures how often.

7. **Adopting costs the content's bytes downstream.** To adopt a local
   edit, the cloud sends the device's own content back, so that the
   device moves its base. A smaller message, a *rebase* with only the
   hash, would do. A detail, but one that grows with the domain's size.

8. **The sizes are small**, with the client's four domains (bytes, as
   deterministic CBOR, with text keys):

   | Message | 128-bit hash | 256-bit hash |
   |---|---|---|
   | state, one domain | 81 | 115 |
   | state, all four domains | 275 | 411 |
   | change (`if_match`, content) | 78 to 141 | 95 to 158 |
   | fetch | 43 | 60 |
   | content | 112 | 112 |
   | audit, one event | 118 | 152 |

   The defaults' contents are 8 to 71 B. The keys' names are a good part
   of each message: integer keys would shrink them, at the cost of
   readability in the tooling.

9. **The invariants held**, and the "no silent overwrite" check needed
   the cloud to record each decision with the hash it overrides: the
   device can't tell an adopt from an overwrite, since both apply a
   change over local edits. The record is what makes the audit complete.

Not yet tried: anything lost, duplicated or reordered; restarts; the
audit queue overflowing; many devices. These are phases 2 and 3.

### Phase 2: faults (2026-12-13)

The transport now duplicates messages (10 %), sometimes after newer ones,
and loses a session's queue at a disconnection (20 %); devices restart
and lose what was in RAM. A randomised run is 4 devices and 300 random
operations (connections, restarts, edits, changes, firmware updates, the
agent), then a healing phase without faults where every device comes
back and an automatic agent, deciding at random, resolves everything;
then the invariants. **1,000 of 1,000 runs pass**, after four changes to
the model. At first, 26 of 200 passed.

1. **The cloud judges by state, not by answers.** A change, or the
   device's answer to it, can be lost: the cloud waited for an answer
   that never came, and the domain stayed `pending` forever. Now the
   answer is only a hint. What decides is what the device reports:
   the change's number, applied; the expected state still, on its way,
   or lost if the report is a connection's full one, and sent again;
   anything else, decided again from that state, a conflict if over
   local edits. (Without the answer at all, the runs still converge:
   checked by removing it.)

2. **Reports need a number.** A late copy of an old report set the
   cloud's view back in time. Each report now has a number, kept in the
   device's storage; the cloud applies a domain's entry only if it is
   newer than the last it applied for that domain. With 10 % of messages
   duplicated, 15 % of reports were late copies (15,426 of 98,484).

3. **`if_match` on the content alone is open to ABA.** A change, resent
   because the first copy seemed lost, arrived after the first had been
   applied and a technician had edited the content back to its old bytes:
   `if_match` held, and the change silently overwrote the edit. Now each
   change has a number, per device and domain; the device keeps the last
   one applied, `n`, with its base, and reports it; a change carries
   `expect`, the `n` it was made for, and applies only if both the
   content and `n` match.

4. **An edit back to the base is invisible.** A technician who sets a
   domain back to the base's bytes leaves content equal to base: by the
   model's definition, no drift. The cloud then sends its desired version
   over it, and only the audit trail shows that someone had acted. It
   happened 7 times in 36,225 edits here, where values are drawn from
   small sets; how often in a plant depends on how technicians work
   ("try a value, then put it back" is plausible). **A question for the
   owner**, with the options below.

5. **Two writers want two counters.** The cloud and the technician both
   write a domain. Findings 3 and 4 come from identifying versions by
   content: a content can come back. A count per writer can't: the
   cloud's `n`, and the technician's edits since the base, `e`, reset by
   each change from the cloud. Together they are a version vector of the
   two writers: `e > 0` is drift, even back at the base's bytes (finding
   4), and `if_match` could be `(n, e)` instead of a hash. The hashes
   would then only identify content, for grouping and fetching. This is
   the owner's first idea, `local_edits`, as a count.

6. **A domain's state must be written at once.** The content, the base
   and `n` change together, and a restart between two writes would leave
   a state that never was. The device's storage must write a domain's
   record atomically: a requirement on the platform, which the simulation
   assumes.

7. **The healing worked with a naive agent.** An agent deciding at random
   among adopt, revert and replace resolved every drift and conflict
   (18,100 and 4,781 here) within a few rounds. It sometimes couldn't
   adopt yet (646 times), because the cloud was still fetching the
   device's content, and retried. The counts say nothing about real
   rates: the operations' mix is arbitrary. Phase 3 is for rates.

The randomised runs also found one fault in the simulation itself, not in
the model: a firmware update without a restart, which no device does.

### Phase 2, continued: the two counters (2026-12-13)

Adopted by the owner after finding 5. Each domain keeps `n`, the last
change from the cloud applied, and `e`, the local edits since; a change
carries `expect: [n, e]` in place of a content hash; drift is `e > 0`.

- **1,000 of 1,000 runs pass**, and the 364 tests, one new: an edit back
  to the base's bytes is drift, and a change from the cloud waits for the
  agent over it. Without the `expect` check, the ABA test and the
  conflict test fail.
- **The edits back to the base were many more than finding 4 counted:**
  9,341 of 36,215 edits here landed on the base's bytes (finding 4
  counted only those the cloud then overwrote). All are now drift, which
  is why the agent had more to resolve: 23,017 drifts and 7,316
  conflicts, from 18,100 and 4,781.
- **A change no longer depends on the hash's length:** 65 to 128 B with
  either. The state report grew by the counts: 92 to 310 B for one to
  four domains with 128-bit hashes, 126 to 446 B with 256-bit ones.
- The device's checks are simpler: it compares two numbers, not hashes,
  and it no longer needs the base's bytes or a conversion to know whether
  it has drifted.

### Phase 3: the fleet and the complex domain (2026-12-13)

10,000 devices through a life: manufacture (70 % with the product's
profile written, each with its own 64-channel calibration), the first
connection, a change to the whole fleet's telemetry while 10 % are offline
and 2 % have a technician's edit on it, the offline devices' return (a
quarter of their sessions expired), an automatic agent, an incompatible
firmware update, an on-site recalibration of 5 % of the devices, and the
agent again. An agent by rules: a technician's calibration is adopted,
other drift reverted, a conflict or unknown base given the desired
version. **The invariants hold**, and 366 tests pass.

1. **Revert must mean "discard the local edits", not "back to the
   base".** The fleet's change skipped the drifted devices, as it should;
   the agent then reverted them to their base, which was older than the
   fleet's change, and so they silently missed it: `telemetry` ended with
   two versions across the fleet. Revert now sends the cloud's desired
   version, which is the base only if nothing was desired since; it then
   needs no base, even an unknown one. The fleet ends with one version of
   each shared domain. The draft's section 2.6 says otherwise.

2. **Adopting a large domain is expensive for nothing.** Adopting a
   technician's calibration sends its 962 B back to the device, only to
   move its base: 1,002 domains, 980 KiB downstream. A *rebase* message,
   with the change's number and the content's hash, about 60 B, would do
   (phase 1, finding 7). For large domains, it should be in the protocol.
   **Done**, after phase 3: adopting sends a rebase, `rebase` with the
   content's hash in place of `content`; the device checks that the hash
   is its content's, and `expect` as for any change. In the fleet, the
   1,002 adoptions now cost 73 B each, 72 KiB in all: 93 % less. Its
   tests ([`test_rebase.py`](test_rebase.py)) fail without the device's
   hash check, and with the content sent again; 370 tests and 1,000
   randomised runs pass.

3. **Text keys are most of a large domain.** A 64-channel calibration is
   1,826 B with text keys, two domains under the 1 KiB limit; the same
   values as arrays (`[ch, offset, gain, tc]`) are 674 B, one domain.
   Large domains want positional arrays or integer keys in their schema,
   and tooling to show them.

4. **Grouping works where it should.** Each shared domain has one
   version across the 10,000 devices, which the cloud stores once; each
   calibration has 10,000, as expected. With calibration in it, the
   cloud's store (18.9 MB) is about what the devices hold (19.7 MB):
   for a per-device domain, the hash only tells the cloud whether it
   has the content.

5. **The costs per device** (messages, bytes):

   | Event | Per device |
   |---|---|
   | First connection (30 % unconfigured) | 3.4 messages, 715 B |
   | A change to the fleet | 2.0 messages, 199 B |
   | The offline devices' return | 0.4 messages, 75 B |
   | An incompatible firmware update | 1 message, 487 B: a full report, no fetch |
   | Recalibration of 5 % of devices | 0.5 messages, 128 B, then 110 B for the agent |

   The full state report with six domains is 487 B, about 75 B a domain:
   with the 16-domain limit, about 1.2 KB.

6. **Storage on a device is mostly the audit queue.** With six domains:
   2.0 KB of contents, 144 B of per-domain records (schema, base, `n`,
   `e`), and 4.2 KB for an audit queue of 32 events: 6.3 KB in all. The
   queue's size is the main choice for a small device, and its events
   could be smaller (the licence as an index, times as differences).

7. **The faults of phase 2 cost little at scale.** Of the 1,000 offline
   devices, a quarter had lost their session; the full report at their
   return had the cloud send their changes again: 994 changes in all, no
   agent needed.

Not covered: real rates of edits and conflicts, which depend on how a
product is operated; the cloud's database; the C code and its cost on a
device. The simulation of 10,000 devices takes about 70 s, most of it
making the calibrations.

### Acknowledgements by the application, at QoS 0 (2026-12-13)

As in the simple model, every message is now QoS 0, and its delivery is
the application's: what isn't answered is sent again by a timer. The
cloud handles a report in four steps: it receives it, records it, sees
the database write succeed, and only then acknowledges it, with
`state_ack` and the report's number. What the report leads to, such as
a fetch or a change, follows the acknowledgement. The randomised runs
now lose 10 % of messages, fail 5 % of the cloud's writes, and duplicate
10 %. **2,000 of 2,000 runs pass**, and so do the fleet's invariants and
385 tests, after two fixes to the model.

1. **The device resends a report as it was,** with the same number,
   until it has the acknowledgement. The reports waiting for one are in
   RAM: a restart's full report replaces them, and so does a newer
   report of the same domains, so there is at most about one per
   domain. A copy that arrives after its acknowledgement was lost is
   recorded again, which changes nothing, and acknowledged again.

2. **The cloud acknowledges a report only once it has stored it;** a
   failed write sends nothing, and the device's resend brings the report
   again. A report older than one already recorded is acknowledged too,
   or the device would resend it forever.

3. **The cloud's messages have no acknowledgement of their own:** the
   device's next report is the answer, as the cloud judges by state
   (phase 2). The cloud resends a change or a fetch not yet answered,
   while the device is connected. A change already applied is answered
   again with a report, not refused, so that a resend whose first copy
   was answered can't look like a conflict. Nothing waits for a device
   that is away: its full report at its return shows what it missed.

4. **Two holes, found by the randomised runs under loss;** QoS 1 had
   hidden them, as the report that settled them always came in the end.
   - A fetch for a content the device no longer has, because the newer
     report was lost, was answered "missing", and the cloud asked again
     at once, forever. The device now answers with its current state, a
     numbered report, and the cloud fetches the right content.
   - A change for a schema the device had left, by a firmware update,
     waited for an answer that couldn't come, and was resent forever:
     the counts it expected were still the device's. It is now void when
     the report is in another schema, and decided again, without a
     conflict.

5. **The cost is an 18-byte acknowledgement for each report:** the first
   connection is 5.6 messages and 755 B per device (3.4 and 715 B at
   QoS 1, whose PUBACKs, at least 4 B each, the simulation didn't
   count); a change to the fleet, 2.9 messages and 216 B (2.0 and 199 B).

### Only what is needed in each message (2026-12-13)

Every field of every message was checked for a use; the topic and the
payload were checked for repeats. **2,000 of 2,000 randomised runs, the
fleet's invariants and 385 tests pass.**

1. **The message type is the topic's alone.** The payload repeated it as
   `t`, a leftover of the simulation, which passed one dictionary around.
   The topic must reach the cloud's ingester in any case, as the serial
   number is only there: a bridge to a queue such as Kafka keeps it, in a
   key or a header. Acknowledgements are on `cfg/state/ack` and
   `cfg/audit/ack`, like the simple model's `register/ack`.

2. **Every payload has `v`, the protocol's version,** as the simple
   model's do. It was missing. A receiver ignores a version it doesn't
   know, and the cloud doesn't acknowledge it.

3. **A change's `id` is gone:** `n` numbers the change in its domain
   already, and the two identify it.

4. **The base is the cloud's alone.** It is change `n`'s content, or at
   `n = 0` what the factory wrote, which the cloud has: the device's
   `base` only repeated it. The cloud keeps a record of each change it
   sent, back to the device's current `n`, and the factory's record of
   each device. It checks them against the device twice: with `e = 0`
   the content must be the base, and the audit event of the first edit on
   change `n` has the base as its content before (events now carry `n`
   and `e`). A wrong record does no harm to the device: no change
   depends on the base. Revert sends the desired version, and adopt the
   device's own hash.
   - **The old check gave false alarms.** It had to trace the device's
     base to a delivery through the reports the cloud had seen, and lost
     or replaced reports broke the trail: 1,532 unknown bases in 2,000
     runs where no record was wrong. With the records there are none,
     and the tests show a wrong or missing record is still found.
   - Two bugs on the way: a domain the factory left empty needs its
     empty base recorded before its first change, and the records of a
     domain without any must not be created by pruning.

5. **A change rejected for itself must be said:** a content not valid in
   its schema, or a rebase whose hash isn't the device's content. The
   state can't show it, so the cloud took it for a change still on its
   way, and resent it forever (3,334 times before the simulation gave
   up). The answer's `result` said so, but the cloud never read it; the
   other results the state shows. The report now has `rejected`, with
   the change's number; the cloud stops, drops it as its desired
   version, and the agent decides. The device checks `expect` before the
   content, so a rebase for a state that has moved is refused, not
   rejected.

6. **The ABA case** no longer comes from a session's queue, which QoS 0
   doesn't have, but from the cloud's resend timer: change 1 is resent
   as the device returns, and applied, then the full report sent before
   it makes the cloud send change 2 for the old counts. The test and the
   diagram now show that; change 2 is still refused.

7. **The sizes:**

   | Message | Before | Now |
   |---|---|---|
   | Acknowledgement | 18 B | 9 B |
   | Change, rebase | 86 B, 73 B | 74 B, 61 B |
   | Full report, six domains | 487 B | 338 B |
   | First connection, per device | 755 B | 506 B |
   | A change to the fleet, per device | 216 B | 147 B |
   | Per-domain records on a device | 24 B | 7 B |

   The payloads only: a topic such as `d2c/SN-00001/cfg/state`, 22 B,
   comes with each.

### What the integrator chooses, and a wind farm (2026-12-14)

The owner's decisions of 2026-12-14 (the draft, 2.11), tried. **404
tests pass, 2,000 of 2,000 randomised runs** with four kinds of device
mixed in each, and the fleet's and the wind farm's invariants.

1. **The integrator's choices are one set of limits** (`Limits` in
   [`recon.py`](recon.py)): the domains, a domain's size, local edits
   or not, the audit queue's length, the licence ID's length, the
   reason code, and the largest packet. A domain must fit one message,
   and a device without local edits has no audit queue: both are
   refused at build time.

2. **The device announces them** in its registration, at each
   connection. The simple model's registration isn't simulated: it is
   taken as delivered before the full report. The cloud refuses at once
   an operator's change larger than the device takes. A change desired
   before the cloud knew the limits waits for the agent, as
   `over_limit`, rather than be sent and rejected.

3. **A device without local edits** needs no licence verifier, sends no
   audit, and never drifts; it takes changes as any device. A met mast's
   sensor node in the wind farm: 2 domains, 60 B of storage, a full
   report of 115 B.

4. **Without an audit queue**, a local edit is still drift, by `e`; the
   cloud gets no event and expects none. The invariant on the audit now
   asks each device for what its queue can give.

5. **The audit goes in batches**, each the oldest events that fit one
   packet, the next once these are acknowledged, so they arrive in
   order. 200 events in packets of 1,024 B arrive complete, and 100
   events through a queue of 64 under 20 % loss and duplicates give 64
   events and 36 counted lost. The gateway's default queue already
   needs two batches: 32 events of about 130 B are more than its
   4,096 B packet.

6. **The licence verifier is the integrator's,** a function the device
   calls; the PoC's signed licence is its example. A licence ID longer
   than the audit keeps is refused. **The reason code** is passed
   through, or left out where the product doesn't want it.

7. **The wind farm** ([`windfarm.py`](windfarm.py)): 300 turbines of
   two models on three sites in two countries, and a met mast per site.
   Every domain is invented for the example. A turbine has 14 domains,
   19.8 KB: its condition monitoring's calibration is 1,152 rows over
   5 domains of up to 4 KB, written as positional tables.

   | Domain | Distinct contents | Size |
   |---|---|---|
   | Grid code, per country (revised in one) | 2 | 979 B |
   | Power curve, per model | 2 | 480 B |
   | Curtailment: flicker, a site's bats, noise near houses | 3 | 17 B to 26 B |
   | Yaw, icing, SCADA points | 1 each | 34 B to 158 B |
   | Blade pitch calibrations, three | 300 each | 33 B |
   | Vibration sensors' calibration, five domains | 300 each | up to 4,088 B |

   - **Hashes group what is shared,** not what is unique: the cloud
     holds 5,341 KiB of contents against 5,813 KiB on the devices, as 91 % of
     the bytes are each turbine's own calibrations. What the grouping
     gives is elsewhere: a grid code's revision is one content sent to
     200 turbines (200 changes of 1,027 B), and which turbines run which
     version is a question about hashes.
   - **A technician's edit costs its bytes upstream once:** the cloud
     fetches the new content (3,518 B for a sensor's domain), and the
     agent's adoption is a 61 B rebase, not those bytes back.
   - **A turbine's full report is 665 B** for 14 domains; a mast's, 115 B.
   - **The audit queue dominates storage again:** 500 events of about
     130 B are 65 KB on a turbine, against 20 KB of contents. On a Linux
     controller that is nothing; it is why a small device has a short
     queue or none.
   - For the client's default limits (the draft, open question 2): the
     turbine needed 14 domains of up to 4 KB, the mast 2 of 256 B. The
     gateway's 16 domains of 1 KB fit neither end, which is why the
     limits are the integrator's.

8. **A finding on the way:** splitting a large domain by encoding it
   again for every row is quadratic, and took two minutes for the farm;
   adding up the rows' sizes takes 5 s. Tooling that splits domains
   must do the same.

### The C spike (2026-12-14)

The device's side in C ([`c/`](c/)), standalone: a message comes in and
goes out as its type and its CBOR payload, storage is behind a hook, and
the limits are build-time settings. The owner's decisions: standalone
first, and the example licence on ECDSA P-256, which a device that speaks
TLS links already; the PoC's licences are P-256 now too.

1. **It behaves as the model.** With `RECON_DEVICE=c` the simulation
   runs the C device in place of Python's, a build for each set of
   limits: **all 463 tests, 2,000 of 2,000 randomised runs**, the fleet
   of 10,000 and the wind farm pass on it. Every message it writes is
   decoded by Python's checker and encoded again to the same bytes. A
   deliberate bug in the C device, an edit that doesn't count, fails 16
   tests.

2. **Its checker is Python's.** The same verdict on the known cases, on
   100,000 random byte strings and on 50,000 mutations of real messages.
   The C hash and the P-256 verifier, against the client's build of
   Mbed TLS, give Python's answers in all 11 cases.

3. **A report waiting for its acknowledgement isn't kept as it was
   sent.** The device keeps only which domains' latest reports wait, and
   the resend timer sends what they have now, numbered anew. The latest
   state is all the cloud uses, so this saves a copy of up to a packet
   for each waiting report. The owner adopted it for the model, with
   report numbers by blocks: the next section.

4. **Its cost on a Cortex-M4, at `-Os`** ([`size.sh`](c/size.sh)):

   | Device | Code | PSA hooks | Storage | RAM beside it | Message buffer | Deepest frame |
   |---|---|---|---|---|---|---|
   | Gateway (defaults) | 5,363 B | 657 B | 20,320 B | 416 B | 4,096 B | 216 B |
   | Without local edits | 4,002 B | 72 B | 17,224 B | 416 B | 4,096 B | 136 B |
   | Without an audit queue | 4,248 B | 657 B | 17,232 B | 416 B | 4,096 B | 136 B |
   | Turbine | 5,441 B | 657 B | 313,504 B | 1,568 B | 16,384 B | 216 B |
   | Met mast | 3,878 B | 72 B | 1,240 B | 128 B | 512 B | 136 B |

   With the next section's report numbers, 64 bits in RAM for each
   domain.

   - **Code: 3.9 KB to 5.4 KB**, as an optional module on its own line,
     as the registration is. The checker, reader and writer are 294
     lines of C, the device 583. Without local edits it loses 1.4 KB.
   - **Crypto: 657 B of glue.** SHA-256 and ECDSA P-256 verification
     are Mbed TLS's, which TLS needs for the server's certificate, so
     they add no code. Without local edits only the hash is left: 72 B.
   - **The stack is small:** the deepest frame is 216 B, a local edit.
     The first build had a 4,208 B frame: a domain's record, content and
     all, built on the stack. It is now written in place.

5. **Storage is the spike's weak point.** Each domain has a slot of the
   largest size, and the spike keeps the whole store in RAM, as its
   `recon_device_t`. The gateway reserves 16 KB for 2 KB of contents,
   the turbine 262 KB for 20 KB. Only the mast's, 1.2 KB, is small
   enough as it is. A real device keeps the contents in flash, packed,
   and in RAM only each domain's counts and hash (about 70 B a domain),
   reading a content when it is fetched or replaced. That layout, and
   its atomic writes (the draft, 2.5), is the next step.

   Done since: "The C spike's storage, in records" below.

Not covered yet: a run on FreeRTOS in QEMU, and the module inside the
client, on its topics and PAL. The run in QEMU is done since: "The C
spike on FreeRTOS, in QEMU" below.

### Resending what the domains have now, numbered by blocks (2026-12-14)

The owner's decision, from the C spike, for the model: the Python device
and the C device both work this way now (the draft, 2.3). **463 tests
and 2,000 of 2,000 randomised runs pass on each**, and the fleet's and
the wind farm's invariants hold.

1. **The device resends what the domains have now.** For each domain it
   keeps the number of the last report that carried it, until that report
   is acknowledged; an acknowledgement of an older report clears nothing.
   The resend timer sends the waiting domains' current state in a new
   report, or a new full report if the full one waits. No copies of
   reports are kept. The randomised runs send as many reports as before:
   153,753 from the Python device, 153,466 from the C device.

2. **A resend that kept its number would write storage each time.** The
   number must rise across restarts, so it was kept in storage; the
   resend timer, every 10 s while the cloud doesn't answer, would write
   it each time. **Report numbers are now a block and a count:** block ×
   65,536 + count. The block is in storage, the next one taken at each
   start and when a block's numbers run out; the count is in RAM.
   Storage is written once a start, and once every 65,535 reports.

3. **It costs 4 bytes in each report and acknowledgement:** a number
   from 65,537 up is 5 bytes in CBOR. An acknowledgement is 13 B (9 B
   before), a six-domain full report 342 B (338 B), the first connection
   524 B per device (506 B), a change to the fleet 155 B (147 B). A
   smaller block would save 2 of those bytes, at a storage write every
   255 reports.

4. **A lost rejection costs one more round.** A report that rejected a
   change has `rejected`; if it is lost, the resend has only the state.
   The cloud then resends the change, and the device rejects it again.

5. **The diagrams show a number as block and count,** "report 1.3", and
   now show a resend as a new report: in "Failed write", the report the
   cloud couldn't store comes again as report 1.3, not report 2 again.

Five new tests: a resend carries the edits made since the lost report;
an older report's acknowledgement clears nothing reported since; numbers
rise across a restart, with one storage write; a block that runs out
takes the next; a lost rejection.

### The C spike's storage, in records (2026-12-14)

The spike's weak point was its storage: a slot of the largest size for
each domain, and all of it in RAM. Now storage is the platform's,
behind two hooks, and RAM keeps only what each message needs.

1. **Storage is records, by number,** each replaced whole: `read(id,
   offset, buf, len)` and `write(id, head, body)`. After a power failure
   a record is the old one or the new one, never a mix, which a flash
   file system or a key-value store gives (LittleFS, NVS, a file renamed
   over another). The records:
   - **the counters** (16 B): the report block, the audit's last
     acknowledged event, and the count of lost events;
   - **a domain** for each slot: its header (88 B: name, schema, `n`,
     `e`, hash, `from`, the last edit's event and time), then its
     content, so content and counts change in one write (2.5);
   - **an audit event** for each place in the queue (104 B), its slot
     the event's number modulo the queue's length.

2. **RAM keeps the headers only:** 96 B a domain with the report it was
   last sent in. A content is read from storage when it is fetched,
   straight into the message buffer, and when a rebase writes the
   record again. An event is read when the audit is sent, twice: once to
   count what fits a packet, once to write it.

3. **A local edit writes two records: the event first, then the
   domain.** Power failing between the two leaves an event newer than
   its domain's last edit, whose number the domain's header keeps. At
   the next start the device finds it and marks it void: that edit never
   happened, and is never sent. An event written the other way round
   would leave an edit with no event, which the audit can't account for.
   If the domain's write is refused, the device marks the event void at
   once.

4. **A lost event is counted in the event that overwrites it.** When
   the queue is full the new event takes the oldest one's place, and
   carries the count of lost events, so the count survives a power
   failure without a write of the counters. At a start the device takes
   the largest count it finds; a void event keeps its count, as the
   event it overwrote is gone all the same.

5. **The start recovers the rest from the records:** the domains from
   their slots, the next event's number from the events and the
   domains' headers, which events are still queued, and the last trusted
   time from the domains' last edits. The firmware converts a domain to
   a new schema itself, reading the content with `recon_read_content`
   and giving the converted one to `recon_update_schema`. If power
   fails, it converts again at the next start.

6. **Power fails at every write, and the invariants hold.** A scenario
   of 17 writes (an edit adopted, a change, three edits offline
   overflowing an audit queue of 2, a firmware update, a restart, a
   change to the new schema) is run once for each write, with power
   failing there, the write done or not. The device restarts from
   storage, connects, and the invariants hold in all 34 runs. With the
   void check removed, 3 tests fail; with the events' counts of lost
   events ignored at a start, 2 fail. An event that forgets the count
   when it overwrites nothing fails none: the cloud has the count by
   then, from the batch that carried it. Seven new tests in all; **470
   tests and 2,000 of 2,000 randomised runs pass** on the C device.

7. **Its cost on a Cortex-M4, at `-Os`** ([`size.sh`](c/size.sh)).
   Storage is now the records at most, each domain full, not RAM:

   | Device | Code | PSA hooks | Storage at most | RAM | Message buffer | Deepest frame |
   |---|---|---|---|---|---|---|
   | Gateway (defaults) | 5,817 B | 657 B | 21,136 B | 1,600 B | 4,096 B | 328 B |
   | Without local edits | 4,086 B | 72 B | 17,808 B | 1,584 B | 4,096 B | 216 B |
   | Without an audit queue | 4,360 B | 657 B | 17,808 B | 1,592 B | 4,096 B | 216 B |
   | Turbine | 5,945 B | 657 B | 319,792 B | 6,208 B | 16,384 B | 336 B |
   | Met mast | 4,034 B | 72 B | 1,392 B | 432 B | 512 B | 216 B |

   - **RAM: 1.6 KB for the gateway, 6.2 KB for the turbine,** down from
     21 KB and 315 KB. What is left is the headers, 96 B a domain, and
     the message buffer.
   - **Code: 450 B more,** for the reads, the records and the recovery.
   - **The deepest frame is 328 B,** a local edit with its event on the
     stack.
   - **Storage at most is what the records take with every domain
     full.** A store that packs records takes what the contents use:
     the turbine's 20 KB of contents and 52 KB of audit, not 262 KB.

### The C spike on FreeRTOS, in QEMU (2026-12-14)

The C device in a firmware for QEMU's mps2-an386, a Cortex-M4 with
FreeRTOS, built at `-Os` as the client's firmware is, with its hash and
licence verifier on the client's Mbed TLS ([`fw/`](fw/)).

1. **The firmware replays the simulation.** [`record.py`](fw/record.py)
   records the C device in the simulation: each call and message it was
   given, each message it sent, each record it wrote, each result. The
   recording covers the PoC's 470 tests, the power failing at every
   write of the storage scenario, and 1,000 randomised runs, up to 1 MB
   of each run's kind. [`replay.c`](fw/replay.c) gives the firmware the
   same, and checks that it sends the same bytes, writes the same
   records and returns the same results.
   - Only what the target can't compute comes from the trace: the
     schema checks, which are the application's, and the storage's
     power failures.
   - The hash and the P-256 verifier are the target's own, on PSA
     Crypto: each licence is verified again on the Cortex-M4.

2. **All of it passes:** 128,414 operations of 2,210 devices, 44,640
   messages and 63,708 record writes, the same as on the host. 13,221
   local edits are taken, each with a licence the target verified.
   Licences that are refused (expired, another device's, a signature
   that doesn't match) are refused on the target too. Limits are
   build-time settings, so this is 16 firmware builds: the randomised
   runs' four kinds of device, the storage scenario's, and the 11 sets
   of limits the tests use, the wind farm's turbine and mast among them.

3. **The records are the same bytes on the Cortex-M4 as on x86-64:**
   every write's bytes are compared, and the structs lay out alike.
   That is a fact of these two ABIs, not a format: a record is read
   only by the firmware that wrote it, or a later one (the `format`
   byte).

4. **The stack, measured:** the operations run in a FreeRTOS task of
   their own, and its high-water mark gives what they use.
   - **About 1.0 KB without local edits:** the device, SHA-256 on PSA
     Crypto, the replay's reading of each operation, and FreeRTOS's
     context. 612 B for a device that only starts.
   - **About 1.6 KB with local edits:** ECDSA P-256 verification adds
     about 600 B.
   The device's own deepest frame is 328 B ([`size.sh`](c/size.sh)).
   Mbed TLS's memory came from the replay's own 24 KB pool, as the
   client gives it (`src/tls/pool.c`).

Two things the recorder had wrong, neither in the device:
- **A `void` function's result.** `ctypes` gave a register's leftover
  as the result of `recon_receive`.
- **The licensing server's key.** One test makes a device in another
  world and gives it this world's verifier afterwards. The trace now
  records the new key; a test's own verifier, not the example's, is
  left out.

Not covered by the replay: real flash, as the records are in RAM behind
the hooks; time, as QEMU isn't cycle-accurate; and the module inside
the client, on its topics and PAL (since: "The module inside the
client" below).

### The module inside the client (2026-12-14)

The C device is now a module of the client, optional as the
registration module is: [`iotc/iotc_recon.h`](../../include/iotc/iotc_recon.h),
[`src/recon/`](../../src/recon/), the `iotc_recon` library. The PoC
builds the same sources: its tests, the randomised runs and the QEMU
replay all run on the module's own device. The replay passes again,
all 128,414 operations in 16 builds, in at most 1.6 KB of stack.

1. **What it does on the client.**
   - It subscribes to `c2d/{serial}/cfg/#` and sends on
     `d2c/{serial}/cfg/<type>`, at QoS 0, through the module interface.
   - Its first full report waits for the registration (the gate,
     REG-8). The registration announces the module and its limits in its
     `config` section: `register.schema.json` takes that beside the
     domains' versions.
   - **The registration module registers; this one configures.** With
     the announcement, the registration module refuses domains of its
     own: one model at a time.
   - An application domain is a name, a schema version, `valid`,
     `apply`, a conversion from older schemas, and an initial content.
     At start, each domain is the stored content or the initial one,
     converted if the firmware's schema is newer, then applied, all
     before the first step.
   - Storage is the PAL's: one record each, `recon_c`, `recon_d<slot>`
     and `recon_e<n>`, replaced whole. The PAL contract now asks for
     that atomic replace, and for `pal_store_read_at`, a part of a record
     from an offset, which the device's reads need.

2. **Messages are answered in the step that read them.** A message
   arrives inside the client's read, where the module mustn't publish.
   So the device now only marks what it owes: a full report, a domain's
   report, a rejection, a content asked for, the audit. The module's
   step sends it all (`recon_flush`). Where the client's queue is full,
   the rest stays owed for the next try, 100 ms later.
   - With a flush after each operation, the messages are the same
     bytes: the PoC's **470 tests pass** on the C device.
   - Flushing at random instead (`RECON_FLUSH=random`) merges reports.
     **2,000 of 2,000 randomised runs pass.** The 8 tests that fail
     expect a message at once or a count of messages.

3. **The checker is a loop now, not a recursion.** The client has no
   recursion, so its stack has a bound (EVT-9). The open containers are
   an array of `RECON_MAX_DEPTH`. It judges random bytes and mutated
   messages as Python's does ([`test_c_cbor.py`](test_c_cbor.py)).

4. **Tested in the client.**
   - **16 unit tests** ([`test_recon.c`](../../tests/unit/test_recon.c)),
     on the fake PAL and broker. They cover the start from storage, from
     the initial content and through a schema's conversion; reports and
     resends; changes, refused contents and fetches; local edits with
     their audit; a restart; and the gate and announcement with the
     registration module.
   - **4 system tests** ([`test_reconciliation.py`](../../tests/system/test_reconciliation.py)):
     the reference application, `iotc-ref --register --recon`, against
     this PoC's cloud, through Mosquitto with the test broker's access
     rules, on MQTT 5 and 3.1.1. They cover the announcement and the
     full report, a change applied, a content the device rejects, a
     restart that applies what storage kept, and a cloud that fetches a
     content it lost.
   - With `--recon`, the reference application's telemetry domain is
     reconciled: the same settings, as CBOR.

5. **Its cost, again** ([`size.sh`](c/size.sh)): the gateway's code is
   6,259 B, up from 5,817 B, for what the device owes and the
   iterative checker. Its RAM is 1,736 B, 8 B more a domain for what
   it owes. The checker's frame is now
   200 B, once, in place of a small frame for each level. The deepest
   frame is still a local edit's, 336 B for the turbine.

Not done yet:
- **Storage on FreeRTOS.** Its PAL has none yet, for any module, so
  the module can't start there until the board port gives it.
- **Local edits in the reference application.** It has no licence
  verifier, so it refuses every local edit. The unit tests and the PoC
  cover them.
- **The client's own domains,** `mqtt` and `debug`, as CBOR domains.
- **The formal documents:** the requirements, the API design, the
  AsyncAPI document's topics and the log events.

## Conclusions

The model works: under duplicated and lost messages, restarts, firmware
updates, local edits, conflicts and a fleet of 10,000 devices, every
device converges with the cloud, no local edit is lost without a
decision, and the audit accounts for every edit. It needed changes the
draft didn't have, all small, none of them a reason to abandon it:

- the cloud's desired version, beside the device's content and base;
- the base with its own schema version;
- the cloud judging by state, not by answers; reports numbered;
- two counts, the cloud's `n` and the technician's `e`, instead of
  content hashes, to say which version a device has and whether it has
  drifted;
- revert as "discard the local edits", and adopt as a rebase (tried);
- every message at QoS 0, a report acknowledged only once the cloud has
  stored it, and resends by timer (tried);
- the message type in the topic only, a version in every payload, and the
  base kept by the cloud alone, checked against the device (tried);
- a resend with what the domains have now, and report numbers by blocks,
  so storage is written once a start (tried);
- for large domains, positional encoding.

The integrator's choices (tried): limits, the audit queue's length or
none, a device without local edits, the licence verifier and the reason
code, announced by the device; the wind farm shows the model at an
industrial scale.

The C spike answers most of what the PoC couldn't: the device's side
is 4.0 KB to 5.9 KB of code on a Cortex-M4, its crypto is what TLS links
already, its stack is small, and it behaves as the model in every test
and randomised run. Its storage is records, written whole, with only
the headers in RAM (1.6 KB for the gateway, 6.2 KB for the turbine), and
a power failure at any write leaves the invariants holding. On
FreeRTOS in QEMU, a Cortex-M4 firmware replays 128,414 operations of
the simulation with the same messages, records and results, verifying
each licence with its own Mbed TLS, in 1.6 KB of stack. It is now a
module of the client, which answers the PoC's cloud over a broker, on
Linux; storage on FreeRTOS and the formal documents are what is left.

