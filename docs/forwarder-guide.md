# The forwarder: an integrator's guide

The forwarding module carries MQTT messages between a broker on the device
and the cloud, by rules, on the client's one cloud connection. Programs on
the device publish to the local broker and read from it. They need no
certificate, no TLS and no cloud code of their own.

This guide is for the integrator who builds the forwarder into a Linux
product. It covers the build, the local file, the local broker's settings,
sizing, the rules from the cloud, diagnostics, and what the forwarder does
and doesn't promise. The design is in [architecture.md](architecture.md),
section 11. The API is [`iotc_fwd.h`](../include/iotc/iotc_fwd.h) and
[`iotc_fwd_linux.h`](../include/iotc/iotc_fwd_linux.h).

```
sensor ─┐                          ┌─ up:   cloud/out/… → d2c/{serial}/fwd/…
logger ─┼─ local broker ─ forwarder (iotc client) ─ TLS ─ cloud
valve  ─┘   (Mosquitto)            └─ down: c2d/{serial}/fwd/… → cloud/in/…
```

## 1. What you get

- **QoS 1 up survives a crash.** The forwarder acknowledges a message to
  the local broker only after the cloud has acknowledged it. If the
  forwarder dies, the broker sends the message again.
- **One cloud connection.** The forwarder uses the client's connection,
  identity and registration, and leaves the application one QoS 1 slot
  or more.
- **Rules from the cloud.** With the registration module, the cloud
  gives the rules: the forwarder forwards nothing until it has (CFG-10,
  FWD-31). The cloud can change the rules, but not the namespaces, which
  only you set. So the cloud can never reach a local
  topic you didn't put under `cloud/in/`, or read one you didn't put
  under `cloud/out/`.
- **MQTT 5 properties.** The content type, the payload format indicator
  and the message expiry pass through both ways, the expiry less the time
  the message waited in the forwarder. A message whose expiry runs out
  there is dropped. Other properties, such as user properties, are
  dropped (FWD-13).
- **Diagnostics.** The forwarder logs events and keeps counters for
  drops, stalls and the local connection.

It needs Linux, the client's MQTT 5 build, and a local broker that speaks
MQTT 5, such as Mosquitto 1.6 or later.

## 2. Building

The forwarder needs larger client buffers than a small device's, so it has
its own preset:

```sh
scripts/podman.sh cmake --preset fwd
scripts/podman.sh cmake --build --preset fwd     # build/fwd/iotc-ref
```

The preset sets CMake's `IOTC_FWD=ON`, and `IOTC_CONFIG_FILE` to
[`config/iotc_fwd_config.h`](../config/iotc_fwd_config.h). That file sizes
the client for the forwarder's defaults, a window of 16 and messages of
16 KiB:

| Setting | Value | Rule |
|---|---|---|
| `IOTC_QOS1_SLOTS` | 17 | At least `window` + `app_reserved_slots` |
| `IOTC_MQTT_BUFFER` | 17408 | At least `max_message` + `IOTC_TOPIC_MAX` + 16: a down message |
| `IOTC_TX_QUEUE` | 34816 | At least the same: an up message; two, so that one can wait while the other goes |

If you change `window` or `max_message`, change this file to match.
A down message of 16 KiB fills a TLS record. Mbed TLS's pool holds one
because PSA doesn't copy the record's buffers (architecture, R-18); a
build with TF-M turns the copies back on, and its pool needs two more
records.
`iotc_fwd_init()` refuses a configuration the client can't hold. It logs
`fwd.failed` with `fwd_why` set to `window` or `message_size`, and `limit`
set to what the build allows.

In your own program, the forwarder is about ten lines. They run after
`iotc_init()` and before the first `iotc_step()`:

```c
static iotc_fwd_t fwd;                 /* with client and pal, the application's */
static iotc_fwd_linux_t sock;
static iotc_fwd_transport_t transport;
static char file[65536];               /* the file, and the strings cfg keeps */
iotc_fwd_config_t cfg;
iotc_json_t rules;
iotc_fwd_why_t why;

/* before iotc_init(), in its iotc_config_t: no default is right (section 5) */
config.limit.messages_per_s = 50;
config.limit.bytes_per_s = 200000;

iotc_fwd_linux_load("/etc/iotc/forwarder.json", file, sizeof(file), &cfg, &rules, &why);
size_t need = iotc_fwd_memory(&cfg);
void *mem = malloc(need);              /* or a static block: the library never allocates */
iotc_fwd_init(&fwd, &client, &cfg, mem, need);
iotc_fwd_set_rules(&fwd, &rules, &why, NULL);
iotc_fwd_linux_transport(&sock, &pal, &fwd.cfg, &transport);
iotc_fwd_start(&fwd, &transport);
```

Check each status. [`app/iotc_ref.c`](../app/iotc_ref.c),
`start_forwarder()`, has the same code with the checks.

**With the registration module,** add `*iotc_fwd_recon_domain(&fwd)` to
the reconciliation module's domains (`iotc_recon_config_t`), before
`iotc_recon_init()`, and don't call `iotc_fwd_set_rules()`: the rules are
the cloud's to give (CFG-10). The forwarder then forwards nothing until
the cloud's `fwd` domain arrives, or the set it kept is restored
(RCN-14). The
`iotc-ref` reference program refuses rules in the local file when it
registers, so a forgotten set can't forward behind the cloud's back.
Without the module, a product with no cloud configuration, the local
file's rules are the only ones, and `iotc_fwd_set_rules()` installs them.

The reference program does all of this with
`iotc-ref --publish-limit 50,200000 --forwarder /etc/iotc/forwarder.json`.

## 3. The local file

Only you write this file, and the cloud can't change anything in it. Its
schema is [`fwd-local.schema.json`](../api/schemas/fwd-local.schema.json),
and the loader refuses anything the schema refuses, including a member it
doesn't know.

```json
{
  "v": 1,
  "local": {
    "broker": "unix:/run/mosquitto/mqtt.sock",
    "username": "iotc-forwarder",
    "password_file": "/etc/iotc/forwarder.pass"
  },
  "memory": { "window": 16, "down_buffer_kib": 256, "max_message_kib": 16 },
  "limits": { "publish_per_s": 50 },
  "fwd": {
    "rules": [
      { "name": "telemetry", "dir": "up", "from": "sensors/+/data", "to": "telemetry/{2}" },
      { "name": "commands", "dir": "down", "from": "cmd/#", "to": "actuators/{#}" }
    ]
  }
}
```

This file is for a forwarder without the registration module, so it has
its rules in `fwd`. With the module, leave `fwd` out: the cloud gives the
rules.

| Member | Default | |
|---|---|---|
| `local.broker` | required | `unix:` and a socket's path, `127.x.y.z:port`, or `[::1]:port`. There is no TLS to the local broker, so no other address is allowed. |
| `local.client_id` | `iotc-forwarder` | |
| `local.username`, `local.password_file` | none | The password is the first line of the file. Make the file readable by the forwarder's user only. |
| `local.keep_alive_s` | 60 | |
| `local.session_expiry_s` | 604800, 7 days | The longest time the forwarder may be down. The broker keeps its queue for that long. |
| `namespaces.local_up`, `local_down` | `cloud/out/`, `cloud/in/` | The forwarder reads the first and writes the second. They must not overlap. |
| `namespaces.cloud_up`, `cloud_down` | `d2c/{serial}/fwd/`, `c2d/{serial}/fwd/` | They must stay under `d2c/{serial}/` and `c2d/{serial}/`. |
| `memory.window` | 16 | Section 5. |
| `memory.down_buffer_kib` | 256 | Section 5. |
| `memory.max_message_kib` | 16 | The largest message, topic and payload. |
| `limits.max_rules` | 32 | |
| `limits.publish_per_s` | the profile's | The forwarder's share of the cloud's publish rate, a second. The default is the cloud profile's whole rate for one connection: 100 for AWS IoT Core, no limit for the generic profile. Set it lower so the forwarder leaves the application its share. |
| `limits.app_reserved_slots` | 1 | The client's QoS 1 slots that the forwarder leaves to the application. |
| `diagnostics.stall_report_ms` | 100 | Shorter stalls are neither logged nor counted as stalls. `window_full_ms` still includes them. |
| `fwd` | no rules | The rules, for a product without the registration module. With it, leave them out: the cloud gives the rules, and `iotc-ref --register` refuses a file that has some. |

**Rules.** A rule matches topics under its direction's source namespace,
with MQTT's wildcards, and builds the target topic from a template.
`{n}` is the source topic's nth level, and `{#}` is the levels that `#`
matched. Within a direction, no two rules may match the same topic. A
rule set is checked whole and refused whole: the forwarder logs
`fwd.rules` with `fwd_why` and the first rule at fault. QoS is kept. The
retain flag is kept only when the rule says `"retain": true`. Ask for
it only on a cloud whose broker keeps retained messages: elsewhere the
rule's messages wait for one that does (section 8).

## 4. The local broker

**Access (FWD-27).** The local namespaces are the boundary of what may
leave or enter the device. Give the forwarder its own user, and let it
read only the up namespace and write only the down one. Let each local
program use only what it should. For Mosquitto:

```
# /etc/mosquitto/conf.d/forwarder.conf
listener 0 /run/mosquitto/mqtt.sock
password_file /etc/mosquitto/passwd
acl_file /etc/mosquitto/acl
```

```
# /etc/mosquitto/acl
user iotc-forwarder
topic read cloud/out/#
topic write cloud/in/#

user sensor
topic write cloud/out/sensors/#
```

A program with fixed topic names has to be moved into the namespace by
the broker, or by changing the program. The forwarder never reads or
writes outside its namespaces. Mosquitto remaps topics only in its bridge
settings.

**Settings (FWD-34).** Within the broker's limits, nothing is lost. Past
them, Mosquitto drops new messages for the forwarder's session, QoS 1
included. It still acknowledges each one to its publisher, so neither the
publisher nor the forwarder is told (PoC-3, finding 2). These settings
decide how much the device survives:

```
persistence true
persistence_location /var/lib/mosquitto/
autosave_interval 60          # or autosave_on_changes: see below
max_queued_messages 10000     # the longest cloud outage you must survive
max_queued_bytes 0            # or a byte limit, for the broker's memory
queue_qos0_messages false     # the default: keep it
max_packet_size 131072        # your cloud profile's payload limit, plus room for the topic
```

| Setting | Why |
|---|---|
| `persistence true` | The forwarder's queue and session survive a restart of the broker. Without it, a restart loses both. |
| `autosave_interval`, `autosave_on_changes` | What a crash of the broker may lose, weighed against how often it writes to flash. With the default, every 30 minutes, a crash lost the whole queue and the session. Saving on every change lost nothing, but writes the whole database each time (finding 8). |
| `max_queued_messages`, `max_queued_bytes` | Size them for the longest stall the product must survive, at the rate your programs publish. They also bound the broker's memory. |
| `queue_qos0_messages false` | With it on, QoS 0 filled the queue, and 40 of 50 QoS 1 messages were lost (finding 4). |
| `max_packet_size` | The cloud profile's payload limit, such as AWS IoT Core's 128 KB, with room for the longest topic. A program that publishes more is refused when it publishes, and with MQTT 5 it is told why ("packet too large"), in its own error handling, where a test of that program finds it. Without it, the forwarder drops the message much later (`fwd.too_large`), where only its logs and counters show it. |

**The cloud profile is the product's limit.** Choose the profile of the
cloud you deploy to, so its payload limit is the cloud's real one. A
message over it is dropped (`fwd.too_large`, at error level, once a
connection): no connection takes it. A message within it but over what
one connection's server advertises (its Maximum Packet Size) waits for
the next connection, and later messages on other cloud topics pass it
(`fwd.over_server`):
the limit is that server's word, and a server set up wrong, or in an
attacker's hands, may give a small one (cloud-interop.md, question 2).
With the generic profile, every limit a server advertises is taken as
its word, so a cloud that really is smaller leaves large messages
waiting until their message expiry.

The forwarder asks for a persistent session, with the expiry in
`local.session_expiry_s`. When the broker had the session and loses it,
the forwarder logs `fwd.session_lost` and counts it: a hint that the
broker lost messages too.

## 5. Sizing

**The window** is the number of QoS 1 messages the forwarder has read
and the cloud hasn't yet acknowledged. It sets the throughput:

> messages a second ≈ window ÷ the cloud's round trip

So 16 places with a 300 ms round trip carry about 50 messages a second. In
PoC-3, 8 places with a 300 ms round trip carried 27 a second (finding 12).
To carry a rate R over a round trip T, you need a window of at least R × T.
The usable window is the smallest of three:

- `memory.window`;
- the client's QoS 1 slots, less `app_reserved_slots` (`IOTC_QOS1_SLOTS`);
- the cloud's Receive Maximum. When it is smaller than the window, the
  forwarder logs `fwd.window`.

A larger window costs memory, and more duplicates after a crash, but no
losses. `window_full_ms` in the counters says how long the window was
full. If it grows steadily, the window, or the cloud, is too small for the
rate.

**The device's publish limit takes the greatest care of all.** The client
limits what the device publishes (MQTT-12), and the forwarder's messages
count. The default, 10 messages and 32 KB a second with a minute's worth
saved, is meant for a device that speaks for itself. A Linux device that
forwards for many machines probably needs another one, and no default can be
right for it. So the forwarder refuses to start (`fwd.failed`,
`publish_limit`) until you have set both rates in `iotc_config_t`'s `limit`
(FWD-36). `IOTC_NO_LIMIT` is accepted, as your decision. Choose them from what
you measured:

- **Measure the real traffic first,** for each topic, over a time that has
  everything in it: a shift, a week, a start of all machines at once, a
  fault that makes many of them speak together. Averages hide the bursts.
- **Look at the topics one by one.** They share one limit. A chatty topic can
  use all of it, and then every rule waits, the important ones too
  (section 8). Find the few that make most of the traffic. Reduce those at
  their source, or leave them out of the rules, before you raise the limit
  for all.
- **Leave room to catch up after an outage.** The local broker keeps the
  QoS 1 messages meanwhile. With r messages a second and a limit of L, an
  outage of T takes r × T ÷ (L − r) to catch up. With 8 a second and a limit of
  10, one hour takes four. The broker's queue must last until then
  (section 4).
- **Count bytes as well as messages.** A few large messages meet the limit on
  bytes long before the one on messages.
- **Know what is lost.** Over the limit, QoS 1 messages wait in the local
  broker, until its queue is full or they expire. QoS 0 messages are dropped
  and counted.
- **Leave the application its share:** `publish_per_s` below the device's
  limit.
- **Stay below the server's own limits.** A server may slow a device down, or
  hold it, for what the device's limit allows. Tell its operators what this
  kind of device sends.
- **Watch it in the field.** Stalls with the cause `rate`, and the problem
  `publish_limit` in the health report, say that the limit is too low, or
  that a machine has gone wrong. Look before you raise it.

**The down buffer** holds messages from the cloud until the local broker
has them. When it is full, the forwarder drops the oldest unsent QoS 0
message first, then the oldest unsent QoS 1 one. Size it for the commands
that may come while the local broker is away.

**Memory.** All of it is given at start, in one block that
`iotc_fwd_memory()` sizes. On x86-64:

> block ≈ (window + 7) × max_message + down_buffer + 1184 × max_rules + 400 × window + 3 KiB

The 7 are the 4 QoS 0 buffers, the local connection's two buffers, and a
scratch buffer.

| Configuration | Block |
|---|---|
| The defaults: window 16, 16 KiB messages, 256 KiB down, 32 rules | 686,208 bytes, 670 KiB |
| Window 8, 4 KiB messages, 64 KiB down, 8 rules | 142,880 bytes, 140 KiB |
| Window 3, 512-byte messages, 4 KiB down, 4 rules | 18,592 bytes, 18 KiB |
| Window 32, 64 KiB messages, 1 MiB down, 64 rules | 3,695,424 bytes, 3.5 MiB |

Each window slot holds a content type of up to `IOTC_CONTENT_TYPE_MAX`
bytes, 128 in the `fwd` build. A down message takes room for its
content type only when it has one.

The `fwd` build's client is larger too: `iotc_t` grows from 4,816 bytes
to 55,464 bytes, mostly in its send queue and MQTT buffer. The module's
own struct, `iotc_fwd_t`, is 616 bytes.

**Code** (`scripts/size.sh fwd`). This is the module's own line, outside
MEM-1 and MEM-2 (FWD-1):

| Part | Bytes |
|---|---|
| Portable: forwarder, local connection, rules (Cortex-M4, `-Os`) | 12,611 (8,109 + 2,566 + 1,936) |
| Linux: the local socket and the local file (x86-64, `-Os`) | 5,161 |

The coreMQTT functions that the local connection calls aren't counted.
The client already links most of them.

## 6. Rules from the cloud

With the registration module, the cloud sends rule sets as the
reconciled domain `fwd`
([`recon/domains/fwd.schema.json`](../api/schemas/recon/domains/fwd.schema.json)):
its content is the rules in CBOR, each rule as in the local file
([`fwd-rules.schema.json`](../api/schemas/fwd-rules.schema.json)). A set is
named by its content's hash, as the cloud has it (FWD-30). The forwarder
works only with the reconciled model (api-design.md, 25.7).

- **A set is checked whole.** If any part is wrong, the device refuses
  the set: its report names the change as rejected (RCN-8), the `fwd.rules`
  event says why, and the old set stays in use.
- **Sets change between messages.** A message is forwarded by one set,
  never half by each.
- **Counters follow the rules' names.** A rule that keeps its name in the
  next set keeps its counts.
- **With registration, nothing until the cloud's set.** A new device's
  `fwd` is the empty map, no rules, and it forwards nothing (FWD-31).
  After a restart, it applies the set it kept, if the PAL keeps the
  reconciled state (on Linux, `iotc-ref --state-dir`); otherwise it starts
  empty again, and its report tells the cloud to send the set again.

The cloud must keep a content within the size the device announces in
its registration, `config.domain_bytes`: in the `fwd` build 16 KiB
(`RECON_DOMAIN_BYTES`, FWD-32), which a change carries within the 17 KiB
MQTT buffer. A rule takes some 100 bytes with short topics, so the
schema's 64 rules fit, but with long ones (topics and templates may each
be 256 characters) a rule takes over 500 bytes, and only about 30 fit.
Keep rules short, or build with larger sizes. What the cloud must
do with domains in general is in [cloud-guide.md](cloud-guide.md).

## 7. Diagnostics

**Log events** ([log-events.md](log-events.md), module `fwd`):

| Event | When |
|---|---|
| `fwd.started`, `fwd.failed` | `iotc_fwd_init()` accepted the configuration, or refused it, with why |
| `fwd.rules` | A rule set was applied or refused |
| `fwd.local` | The local connection entered a state. An end has its why, such as `closed`, `socket` or `timeout`. |
| `fwd.session_lost` | The local broker had lost the forwarder's session |
| `fwd.stall` | Up forwarding stalled for longer than `stall_report_ms`, with its length, the cause that began it and the one it ended under |
| `fwd.window` | The cloud allows fewer QoS 1 messages in flight than the window |
| `fwd.cloud_limits` | The cloud takes no QoS 1, or no retained messages, on this connection: those messages wait for the next connection |
| `fwd.over_server` | Once a connection: a message within the profile's limit but over this server's Maximum Packet Size waits for the next connection, with its rule, size and the limit |
| `fwd.too_large` | Once a connection, at error level: a message over the profile's limit was dropped, with its rule and size. A sender doesn't know the product's limit. |
| `fwd.dropped` | Each dropped message, at debug level |

**Counters.** `iotc_fwd_stats()` and `iotc_fwd_rule_stats()` can be read
from any task. Watch these:

| Counter | Meaning |
|---|---|
| `up.dropped[qos0_stall]` | QoS 0 dropped while the cloud stalled: expected, but how many? |
| `up.dropped[no_rule]`, `down.dropped[no_rule]` | Messages in a namespace that no rule matched |
| `down.dropped[buffer_full]` | Commands lost: the down buffer is too small, or the local broker is away too long |
| `up.dropped[expired]`, `down.dropped[expired]` | Messages whose message expiry ran out while they waited in the forwarder |
| `up.dropped[too_large]` | Messages over the profile's limit, or the local broker's down: a sender doesn't know the product's limit |
| `over_server` | Messages that waited because a server's Maximum Packet Size was below them: a cloud set up smaller than the profile, or one that shouldn't be trusted |
| `no_retain` | Retained messages that waited because a server kept no retained messages: a rule asking for retain on a cloud without it, or a server that shouldn't be trusted |
| `up_props_dropped`, `down_props_dropped` | Messages forwarded without a content type the other side couldn't take: longer than `IOTC_CONTENT_TYPE_MAX`, or not UTF-8 |
| `stalls`, `stalled_ms` by cause | Stalls longer than `stall_report_ms`: each counts once in `stalls`, under the cause that began it, and each cause's time within it goes to that cause's `stalled_ms`. `slots_full`: the cloud is slow. `gated`: registration holds the device's publishes. `disconnected`: the cloud connection is down. `rate`: the forwarder is at `publish_per_s`. `qos`: the cloud takes no QoS 1 on this connection. |
| `window_full_ms`, `window_peak` | Section 5 |
| `local_sessions_lost` | The local broker lost messages |
| `latency_max_ms`, `latency_hist` | From local receipt to the cloud's PUBACK |

## 8. What the forwarder doesn't promise

- **Up is at least once.** After a crash of the forwarder, the cloud may
  get up to a window of messages twice, after newer ones. A PUBACK that
  was waiting when the local connection ended has the same effect. The
  cloud should treat messages as idempotent, or use an ID in the
  payload.
- **QoS 0 is dropped when the cloud stalls,** and for one round trip
  after: it would take room that QoS 1 needs. Not when the cloud takes
  no QoS 1 at all (stall cause `qos`): QoS 1 then waits, held by the
  local broker too, for a connection that takes it, and QoS 0 on other
  cloud topics goes past it. A message over one server's Maximum
  Packet Size waits the same way, and later messages on other topics
  pass it.
- **Order is kept per cloud topic,** not across topics. Nothing
  overtakes an older message on its own cloud topic: a later QoS 1
  waits behind it, and a later QoS 0, which can't wait, is dropped and
  counted (`up.dropped[qos0_stall]`). So a topic's latest message, and
  the cloud's retained message on it, is always its newest
  (cloud-interop.md, question 3). Messages on different topics may
  arrive out of the order they were published in: a consumer that
  needs an order across topics needs a sequence number or a time in
  the payload.
- **A retained message waits for a cloud that keeps it.** On a
  connection whose server keeps no retained messages
  (`fwd.cloud_limits`), a retained QoS 1 message waits for the next
  connection, counted (`no_retain`), and later messages on other topics
  pass it; a retained QoS 0 is dropped. Sent without its flag, it would
  leave the cloud's older retained value standing for new subscribers
  (cloud-interop.md, question 4). On a cloud that keeps none at all, a
  rule's `retain` holds its topics until their messages expire.
- **Nothing comes down before the registration is stored.** With the
  registration module, a message on `c2d/{serial}/fwd/...` that arrives
  before the cloud has answered the connection's registration `stored`,
  or while it holds or refuses the device, is acknowledged and dropped
  (`mqtt.gated`; REG-15): a held device's forwarder does nothing. What
  a technician on site needs then belongs on the application's own local
  interface ([cloud-guide.md](cloud-guide.md), section 6).
- **Down QoS 1 is safe only as far as the down buffer.** The client
  acknowledges a message to the cloud once the forwarder has it in
  memory. A crash of the forwarder before the local broker takes it loses
  it.
- **The local broker's own limits and crashes lose messages** without
  telling anyone (section 4). The forwarder can only report the hints.
- **One stalled direction stalls every rule in it.** Every up rule shares
  the one local connection and the one cloud connection.
- **If the local broker loses the session during a cloud outage,** the
  forwarder stops reading until the cloud takes the messages it still
  holds. Until then the local connection times out and reconnects,
  every keep-alive or so, and logs `fwd.local` each time. Nothing is
  lost, because the broker keeps the new session's queue.
- **`publish_per_s` defaults to the profile's whole rate.** AWS IoT
  Core's 100 a second counts both directions on the connection, and the
  application's publishes too, so the default can still reach the limit.
  Set the forwarder's share yourself.
- **The forwarder runs on Linux only, and needs MQTT 5 on both sides.**
