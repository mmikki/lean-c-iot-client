# PoC: configuration reconciliation

Status, 2026-12-13: **plan, for the owner's review.** No code yet.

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
| **Device** | Its storage: each domain's content and base hash, the audit queue, the last trusted time. It checks deterministic CBOR, verifies licences, and applies changes with `if_match`. It can restart at any step. |
| **Factory** | Writes a default profile, or nothing, and tells the cloud, or forgets to. |
| **Technician's tool** | Encodes an edit in deterministic CBOR, with a licence signed by the licensing server (Ed25519), for one device and a list of domains, short-lived. |
| **Firmware update** | Moves a domain to a new schema, compatible or not, with a conversion that the device and the cloud both run. |
| **Transport** | Between the device and the cloud, with MQTT's guarantees and their limits: QoS 1 is at least once, so messages may be duplicated; a connection can drop at any point; a device can be offline for long. Faults are injected by the seed. |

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
RFC 7049, which isn't the same.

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

- The client's C code, and its cost on a device: question 4 gives only a
  first sign. The cost is assessed once the model is complete.
- A real MQTT broker, real topics and the exact message formats.
- A cloud's database technology, its scale, and its user interface.
- Domains that depend on each other, and licences wider than one device
  (excluded by the draft, at first).

## 7. How it will run

```sh
python3 -m pytest poc/config-reconciliation
python3 poc/config-reconciliation/fleet.py --devices 10000 --seed 1
```

Python 3 with pytest, and the `cryptography` package for the licences'
signatures. Nothing else.

## Findings

None yet.
