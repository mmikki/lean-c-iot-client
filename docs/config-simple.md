# The simple configuration model

**Status:** kept for teaching, and not deployed (decided by the owner on
2026-12-15; api-design.md, section 25). The client's default is the
reconciled model ([config-reconciliation.md](config-reconciliation.md)).
This one stays built and tested by `scripts/check.sh`, so students of
IoT architecture can build it, run it and compare it with the reconciled
one: [configuration-models.md](configuration-models.md) sets the two
side by side.

Its requirements are CFG-1 to CFG-10 (requirements, section 4.10), its
reasons [client-plan.md](client-plan.md), section 6, and its messages
[asyncapi-simple.yaml](../api/asyncapi-simple.yaml), with the schemas in
[api/schemas/simple/](../api/schemas/simple/).

## 1. The model

The cloud configures the device in **domains**, each owned by one part
of the device and changed on its own. Each is a **name, a version and a
JSON object**, sent whole:

| Domain | Owner | Settings |
|---|---|---|
| `debug` | the client | the log level of each module |
| `mqtt` | the client | the keep-alive and the reconnect backoff, from the next connection |
| application domains | the application | such as the reference application's `telemetry`: on or off, and its interval |

The cloud sends a domain on `c2d/{serial}/config/{domain}`, and the
device answers on `d2c/{serial}/config/{domain}/ack`:

```json
{ "v": 1, "version": "3", "settings": { "keep_alive_s": 300 } }
```

```json
{ "v": 1, "version": "3", "result": "applied_next_connection" }
```

The registration's `config` section gives the version of each domain the
device has, `"0"` for none:

```json
"config": { "debug": "0", "mqtt": "0", "telemetry": "0" }
```

After storing the registration, the cloud sends every domain whose
version differs from what it wants. The device asks for nothing.

**The cloud is authoritative** (CFG-10). A domain that controls
capabilities starts with them off, and `"0"` means off: the cloud
enables what it wants by sending the domain complete, and a setting it
leaves out is off, not a default. The client's `debug` and `mqtt` are
parameters, with no "off": they start at built-in values.

## 2. Running it

- `scripts/tour.sh --simple` runs the tour in this model
  ([quick-start.md](quick-start.md); `tests/system/simple/test_simple_tour.py`):
  the device registers with `"telemetry": "0"`, the cloud enables
  telemetry and changes its interval, each domain acknowledged.
- `iotc-ref-simple --register` is the reference application in this
  model; with `--state-dir DIR` it keeps its domains across a restart.
  It is built beside `iotc-ref` in every Linux build.
- `tests/system/simple/` has its system tests, and
  `tests/unit/test_cfg_simple.c` its unit tests.

The forwarder's rules are a reconciled domain only (FWD-25):
`iotc-ref-simple` refuses `--forwarder`. The firmware is reconciled only.

## 3. In the device

A module beside registration, `iotc_cfg_simple_t`
([iotc_cfg_simple.h](../include/iotc/iotc_cfg_simple.h), `src/cfg_simple/`).
The application gives it a handler for each domain it owns, starts it,
and gives registration its hook. From
[app/ref_simple.c](../app/ref_simple.c) and
[app/iotc_ref.c](../app/iotc_ref.c), shortened:

```c
static const iotc_cfg_domain_t domains[] = {
    { "telemetry", telemetry_check, telemetry_apply, NULL, false },
};
iotc_cfg_simple_config_t sc = { domains, 1, on_cfg_event, NULL };
iotc_reg_config_t rc = { 0 };

iotc_cfg_simple_init(&simple, &client, &sc);   /* applies what the store kept */
rc.sections = sections;
rc.n_sections = 1;
rc.model = iotc_cfg_simple_model(&simple);     /* the config section, and the wait for its SUBACK */
iotc_reg_init(&reg, &client, &rc);
```

- **`check()`** looks at the whole domain and changes nothing; it refuses
  it whole, with a reason, if any part is wrong (CFG-2). It says when
  the domain takes effect: now, or from the next connection (CFG-3).
- **`apply()`** applies what `check()` accepted, and can't fail.
- **A domain no handler owns** is refused as `unknown domain`.
- **Kept across a restart** (CFG-6): each domain applied but `debug` is
  written to the PAL's store, and `iotc_cfg_simple_init()` checks and
  applies it again at the next start. A damaged record is erased, and
  its domain starts at `"0"`.
- **Before registration's answer**, `stored` or `hold`, a domain is
  ignored, without an answer, and the acknowledgements wait. Held, the
  gate shut, the device still takes domains and acknowledges them
  (REG-13); once answered, until the connection ends.

## 4. For the cloud

**What to send, and when.** After storing the registration and sending
`stored`, send every domain whose version differs from the database's.
Send a domain assigned later at once if the device is connected;
otherwise its next registration brings it.

- **Versions are opaque strings,** compared for equality only, up to 64
  characters of `A-Z a-z 0-9 . _ : + = -`.
- **"0" means none:** the device has no configuration of that domain from
  you. Its capabilities are off, or its parameters at their built-in
  values. A device that keeps its configuration reports the versions it
  kept after a restart, every domain but `debug`, which is never kept.
  One that doesn't reports "0" for every domain after every boot, and
  you send them all again (CFG-5). A kept domain that fails its check at
  start is dropped, and reported as "0".
- **Only after `stored`.** A domain that arrives before the device has
  its acknowledgement is ignored, without an answer. If the
  acknowledgement was lost, your resend covers it.
- **QoS 0, not retained.** Send again until you have the acknowledgement,
  with backoff. A resent version is checked and applied again, which
  leaves the device as it was, and acknowledged again.

**The answers:**

| `result` | Meaning | What to do |
|---|---|---|
| `applied` | In effect now. | Record the version. |
| `applied_next_connection` | In effect from the next connection, such as a new keep-alive (CFG-3). | Record the version. |
| `refused` | Nothing of it was applied; `reason` says why. `unknown domain` if nothing on the device owns it (CFG-2). | Don't resend that version. Alarm, fix it, and send a new version. |

**Never answered.** A domain whose topic, JSON or `version` the device
can't read is ignored without an answer, as is one too large for it.
Resending it won't help. Validate every domain against its schema before
you send it, and give up after a few resends with an alarm.

**Size (CFG-9).** A domain must fit the device's receive buffer, whose
size the registration gives as `client.max_packet`: 1,024 bytes in the
default build. The limit is for the whole MQTT packet, so leave room for
the topic and some 10 bytes of header. Split what doesn't fit into more
domains.

**The client's domains:**
- `debug`: log levels by module
  ([debug.schema.json](../api/schemas/simple/domains/debug.schema.json)).
  A level more detailed than the device's build kept logs what the build
  kept. It starts at the most detailed level the build kept
  (`IOTC_LOG_LEVEL`: `debug` by default; LOG-3).
- `mqtt`: the keep-alive and the reconnect backoff
  ([mqtt.schema.json](../api/schemas/simple/domains/mqtt.schema.json)),
  from the next connection. It starts at the application's keep-alive
  (the reference application: 60 s), reconnect backoff from 1 s to 60 s,
  and after a refusal a delay from 10 minutes, doubling with each
  refusal in a row up to 6 hours (CONN-9, CONN-10).

## 5. Where it stops

The simple model is easy to follow, and that is why it is kept. What it
can't do is why it isn't the default:
- **No local edits.** A technician's change on the device has nowhere to
  go: the device would differ from the cloud, and nothing would say so.
- **A version is a name, not the content.** The cloud can't tell whether
  a device's domain is what it intends, only whether its version string
  matches; two clouds, or a restored backup, can disagree unseen.
- **A domain is sent whole each time,** and acknowledged as applied, not
  reported as a state; there is no audit of what changed when.
- **No fallback.** `mqtt` content whose keep-alive the broker refuses
  can cut the device off until the cloud reaches it some other way. The
  reconciled model takes such a change back by itself (RCN-22); the
  simple model has no way to report a change taken back after it was
  acknowledged, and is left as it is (api-design.md, 30.7).
- **No limit on how often.** Each domain that comes is applied and
  stored, so whoever sends without end wears out the flash. The
  reconciled model has a limit (CMD-4).
- **Not in the limited policy.** The cloud guide keeps a device limited
  at the broker until it is released, to its registration and the
  reconciled model's `cfg` topics ([cloud-guide.md](cloud-guide.md),
  section 2). The simple model's `config` topics aren't among them, so
  a device using it must be released before it can be configured: the
  model is for learning, not for deployment (api-design.md, 32.9).

[configuration-models.md](configuration-models.md) has the comparison,
with what each costs on a device.
