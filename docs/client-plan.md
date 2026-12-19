# Planning the client: authorization, registration and configuration

Status: **decided** on 2026-12-08. The owner's answers (marked **WA**,
working assumptions while planning) are now requirements: requirements.md,
section 4.10. This page keeps the reasons. Where it and the requirements
differ, the requirements win. Its configuration (section 6) is the
simple model's, which is now kept for teaching; the client's default is
the reconciled model (api-design.md, section 25), with its own topics,
`cfg/#`.

## 1. Where we are

**Authentication is settled.** The device proves who it is with its IEEE
802.1AR IDevID in mutual TLS (ID-1, ID-2, D-11). The key never leaves the
token, and the IDevID never expires. With AWS IoT Core, just-in-time
registration (JITR) registers the certificate on its first connection
(CLOUD-5).

**This plan covers what comes after:**
- what the device may do once the server knows who it is: authorization
  (section 2), and the topic layout that makes it simple (section 3);
- how the device makes itself known to the cloud: registration (sections 4
  and 5);
- how the cloud configures it (section 6);
- what the client does when it isn't allowed something (section 7);
- how to test it all (section 8).

## 2. Authorization: tie the topics to the certificate

**The rule:** the server authorizes a device by the identity in its
certificate, never by something the device chooses itself, such as its
client ID or a field in a payload. If device A could connect with device
B's client ID, or say "I am B" in a message, then topics that name B would
not protect B.

**The identity (WA): the subject serialNumber,** where 802.1AR puts it. A
well-designed serial number encodes the device's type as well as the
individual device, so it gives the full product identity on its own. That
is the pattern to recommend to manufacturers, and it saves a topic level
(section 3). Servers that can use only the common name, such as Mosquitto,
get IDevIDs whose common name is the serial number; the harness's test
IDevIDs already are. ID-10 lets the client derive its MQTT client ID from
the same field.

| Field | Server support |
|---|---|
| Subject serialNumber | AWS IoT Core: the policy variable `${iot:Certificate.Subject.SerialNumber}`. Mosquitto: no. |
| Subject common name | AWS IoT Core: `${iot:Certificate.Subject.CommonName}`. Mosquitto: `use_identity_as_username`, then `%u` in ACL patterns. |
| HardwareModuleName's serial, in subjectAltName | Neither, as far as we know. |

**One policy (WA).** The device may always publish to and subscribe in its
own namespace, registered or not. The cloud's back end ignores data from
devices it doesn't know. It is simple, and can change later to a narrow
policy that widens at registration: the client handles refused operations
anyway (section 7), so it needs no change for that.

The price: an unknown or rogue device can publish within its own
namespace. **The cloud must monitor for that,** and shut such a device
out automatically, for example by revoking its certificate or detaching
its policy. That is the cloud's job, not the client's, but the system
isn't safe without it.

**With AWS IoT Core,** one policy, attached to the manufacturer's CA or
by the JITR function to each certificate, binds everything to the serial
number:

```json
{ "Effect": "Allow", "Action": "iot:Connect",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:client/${iot:Certificate.Subject.SerialNumber}" },
{ "Effect": "Allow", "Action": "iot:Publish",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:topic/d2c/${iot:Certificate.Subject.SerialNumber}/*" },
{ "Effect": "Allow", "Action": "iot:Subscribe",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:topicfilter/c2d/${iot:Certificate.Subject.SerialNumber}/*" },
{ "Effect": "Allow", "Action": "iot:Receive",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:topic/c2d/${iot:Certificate.Subject.SerialNumber}/*" }
```

The `Connect` statement also ties the client ID to the serial number, so no
device can take another's client ID and push it off.

## 3. Topic layout (WA)

```
d2c/{serial}/...    device to cloud: the device publishes
c2d/{serial}/...    cloud to device: the device subscribes to c2d/{serial}/#
```

**Changed by the owner on 2026-12-08:** the registration module
subscribes to the topics it reads, `c2d/{serial}/register/ack` and
`c2d/{serial}/config/+`, not `c2d/{serial}/#`, which would overlap the
application's topics (REG-4; architecture, D-19, as technical debt).

- **One rule per direction:** the identity sits at a fixed level, so one
  ACL pattern or policy statement covers every device.
- **The cloud subscribes broadly:** direction first lets the back end use
  `d2c/+/register` or `d2c/#`.
- **No product prefix:** the serial number carries the product (section 2).
- **No clash** with AWS's reserved topics, which start with `$aws/`.

The topics so far:

| Topic | Direction | Content |
|---|---|---|
| `d2c/{serial}/register` | device to cloud | the registration (section 5) |
| `c2d/{serial}/register/ack` | cloud to device | its acknowledgement |
| `c2d/{serial}/config/{domain}` | cloud to device | one configuration domain (section 6) |
| `d2c/{serial}/config/{domain}/ack` | device to cloud | the device applied it, or why not |
| `d2c/{serial}/...`, `c2d/{serial}/...` | both | the application's own topics |

The client library fixes only the layout and its own topics, in a profile.
The application chooses the rest.

## 4. The registration exchange

### 4.1 Acknowledged by the application, sent with QoS 0 (WA)

An MQTT PUBACK only says the broker got the message. It says nothing
about whether the cloud's back end handled it, and that is what matters
here. The only fully safe pattern is an **end-to-end acknowledgement from
the application:** the cloud's handler stores the registration, and only
then acknowledges it. Until the device has that acknowledgement, it sends
the registration again.

With that in place, MQTT's QoS 1 adds nothing, and costs:
- an in-flight slot (MQTT-5) and a stored copy of the message;
- with a persistent session, a stale registration replayed after a
  reconnect, next to the new one.

So the registration and its acknowledgement are both QoS 0. Either can be
lost, and the device simply asks again. That makes the cloud's handler
**idempotent:** a second registration with the same request ID stores
nothing new and gets the same acknowledgement.

```mermaid
sequenceDiagram
    participant D as Device
    participant B as MQTT server
    participant C as Cloud handler
    participant DB as Device database
    D->>B: CONNECT, mutual TLS with the IDevID
    B-->>D: CONNACK
    D->>B: SUBSCRIBE c2d/{serial}/register/ack, c2d/{serial}/config/+
    B-->>D: SUBACKs
    Note over D: only now publish: the acknowledgement<br/>must not come before the subscription
    D->>B: PUBLISH d2c/{serial}/register (QoS 0)
    B->>C: the registration
    C->>DB: store it
    DB-->>C: stored
    C->>B: PUBLISH c2d/{serial}/register/ack (QoS 0)
    B->>D: the acknowledgement
    Note over D: no acknowledgement in time:<br/>send again, with backoff
```

**The same pattern serves the configuration** (section 6), and later any
exchange that mustn't be lost. Worth building once, in the module, as a
small "request until acknowledged" helper: request ID, timeout, backoff
and a limit of one outstanding request per topic.

### 4.2 On every connection (WA)

The device registers on every connection, as an idempotent "hello". A
lost acknowledgement or a reset only means asking again. The device stores
nothing, which fits ID-4 (it never writes to its identity), and the cloud
learns at once of a firmware change. It is wasteful on an unstable
connection, and can be optimized later, for example by skipping it when
nothing has changed since the last acknowledgement.

### 4.3 No pending state (WA)

The cloud acknowledges every registration it has stored. Whether the
device is put to use is a separate step: a person or an automatic system
assigns it the configurations for its intended role, in the device
database. The device learns of that when the configurations arrive
(section 6). So the acknowledgement has two answers only:

| Answer | Meaning | What the device does |
|---|---|---|
| `stored` | The cloud has the registration. | Stop sending it on this connection. The device is now registered (section 4.4). Wait for configuration. |
| `refused` | The cloud won't serve this device, for example because the payload's serial number doesn't match the certificate. | Report it to the application. Don't send again on this connection; back off for a long time before the next. |

### 4.4 The device's states are kept apart (WA)

The application may not publish before the registration is acknowledged.
Even where the server would allow it (one policy, section 2), a device
behaves as the state it is in, so the cloud never sees data from a device
it hasn't stored:

| State | What may be sent |
|---|---|
| Connected, not registered | Only the module's own messages: the registration. |
| Registered | The configuration acknowledgements, and the application's messages. |

**The client enforces it,** not the application's good manners: before
the acknowledgement, a publish to an application topic fails at once with
a clear error, and the module tells the application when the device
becomes registered. Each new connection starts again as not registered.

## 5. The registration payload

### 5.1 Three owners, one message

The registration is the device's state as the cloud should know it. Its
parts come from different owners, and the module shouldn't know any of
them in detail:

| Section | Owner | Examples |
|---|---|---|
| `platform` | The platform: firmware build, board, boot | model, firmware version, boot count and reason |
| `client` | The client library itself | MQTT version, TLS version, the largest packet it can receive |
| `app` | The application | its own version, the features it has |
| `config` | The module | the version of each configuration domain the device has now (section 6) |

**Proposal:** the module builds the message from **sections**, each a
name and a function that writes one JSON object into the message. The
platform's section comes through the PAL, a "file-like object" the
platform fills in from what it knows; the application registers its own.
The module adds `v`, `req` and `serial`, and checks that the whole fits.

```c
/* A sketch, not an API yet. */
typedef int (*reg_section_fn)(json_writer_t *w, void *ctx);
int reg_add_section(reg_t *r, const char *name, reg_section_fn fn, void *ctx);
```

A section writes key-value pairs with a small writer that escapes strings
and refuses to overflow, without `snprintf` (Q-11).

### 5.2 The message

```json
{
  "v": 1,
  "req": "9c1f2a07",
  "serial": "SN0300",
  "platform": { "model": "sensor-x", "fw": "1.2.0",
                "boot": { "count": 17, "reason": "watchdog" } },
  "client": { "mqtt": 5, "tls": "1.3", "max_packet": 1024 },
  "app": { "version": "0.4.1" },
  "config": { "debug": 3, "mqtt": 1 }
}
```

- **`v`:** the payload's own version, so the format can grow.
- **`req`:** the request ID, 32 random bits for each connection, from the
  platform's random source, so a restart doesn't repeat one (WA). It stays
  the same for every resend on one connection, so the cloud can tell a
  resend from a new registration.
- **`serial`:** for the cloud to cross-check only. The cloud takes the
  identity from the connection, never from here (section 2). A mismatch is
  refused and raised as an alarm.
- **`client.max_packet`:** the largest packet the device can receive
  (MQTT-8). The cloud must keep every configuration domain within it: a
  message that doesn't fit is lost.
- **`config`:** which version of each domain the device has, so the cloud
  sends only what changed (section 6).

The acknowledgement:

```json
{ "v": 1, "req": "9c1f2a07", "result": "stored", "time": "2026-12-08T10:00:00Z" }
```

`time` is the cloud's time. It helps before SNTP (Q-8) but can't replace
it: a time from the server can't be used to check that same server's
certificate dates.

**What the device never gets here:** new credentials. It keeps its IDevID
(D-11). An LDevID would come in this exchange only if a need arises (ID-8).

### 5.3 JSON, read with coreJSON (WA)

- **Writing** the message needs no library: the section writer in 5.1.
- **Reading** acknowledgements and configuration uses coreJSON, from the
  same FreeRTOS family as coreMQTT. It doesn't allocate, and works on the
  message in place. Its size on the Cortex-M4 is to measure, and we
  reconsider if it shows limitations.
- The module is optional (section 9, decided), so its code comes on top of
  the core's MEM-2 budget, as a separate line in the measurements.

## 6. Configuration domains

**Since step 15 this is the simple model, kept for teaching** (api-design.md,
section 25): the client's default is the reconciled model
([config-reconciliation.md](config-reconciliation.md)).
[config-simple.md](config-simple.md) describes the simple model as it was
built, and [configuration-models.md](configuration-models.md) compares
the two. This section keeps the reasons it was first designed this way.

### 6.1 The idea

The cloud configures the device in separate **domains**, each owned by one
part of the device and each changed on its own:

| Domain | Owner | Examples |
|---|---|---|
| `debug` | the client and the application | log level per module; on more capable devices, more detailed logging, for resolving field issues |
| `mqtt` | the client | keep-alive, reconnect backoff limits |
| application domains | the application | telemetry on or off and its interval |

Each domain is a **name, a version and a JSON object.** The cloud sends a
domain on `c2d/{serial}/config/{domain}`; the device applies it and
acknowledges with the version it applied, or a refusal and its reason, on
`d2c/{serial}/config/{domain}/ack`. Same pattern as registration
(section 4.1): QoS 0, and the cloud sends again until it has the
acknowledgement.

```json
{ "v": 1, "version": 7, "level": { "default": "info", "reg": "debug" } }
```

```json
{ "v": 1, "version": 7, "result": "applied" }
```

### 6.2 How it fits registration

The registration's `config` section tells the cloud which version of each
domain the device has. After storing the registration, the cloud compares
it with the database and sends every domain that differs. A configuration
assigned later, by a person or an automatic system, is sent at once if the
device is connected, and otherwise at its next registration. The device
asks for nothing; the cloud knows what it must send.

**The cloud is authoritative** (owner, 2026-12-12; CFG-10). A domain that
controls capabilities, what sends data or acts, such as telemetry or the
forwarder's rules, starts with them off, and version 0 means off. The
cloud enables what it wants by sending the domain complete; a setting it
leaves out is off, not a default. So the cloud never needs to know a
firmware's defaults, and a device it has never configured does nothing it
wasn't asked to. The client's own domains, `debug` and `mqtt`, are
parameters, with no "off": they start at built-in values. A device that
reports its built-in configuration's identity instead of 0, for advanced
devices, would need its own design (section 6.3).

### 6.3 Kept across a restart (WA)

**Built for Linux** (CFG-6; api-design.md, section 19): the device keeps
each domain it applied, but `debug`, and applies it again at the next
start. FreeRTOS's storage waits for the hardware. A device without storage
starts each boot with its capabilities off and its parameters at their
built-in values, reports version 0 for every domain, and the cloud sends
them all again (CFG-5, CFG-10).

**Why storing them was needed,** from the first plan:
Resending every domain on every boot, and with this plan on every
connection, costs too much traffic for many SIM data plans, and most for
capable devices with many large configurations. Adding it should mean:
- a storage interface in the PAL, for the domains' JSON and versions;
- the registration's `config` section reporting the stored versions, which
  it already carries, so the cloud sends only what changed;
- a stored domain checked like a received one before it is applied, and a
  broken one discarded, falling back to version 0: its capabilities off,
  its parameters at their built-in values.

**Versions may not be enough later.** With many large configurations,
assigned from more than one place, a version number per domain may not
tell the cloud reliably whether the device has what it should. A
**hash of each domain's content** would: the device reports the hashes,
and the cloud compares them with the hashes of what it intends. Not for
the first version, but the `config` section's values should be treated as
opaque by the device's module, so they can become hashes without changing
it.

### 6.4 In the device

**Proposal:** like the sections, each domain is a name and a handler that
the client or the application registers. The handler gets the domain's
JSON, checks it all before applying anything, and returns "applied" or a
reason. A domain no handler knows is refused as unknown, never ignored.

Some settings can't change on a live connection, such as the keep-alive,
which is sent in CONNECT. Their handler applies them from the next
connection, and says so in its acknowledgement.

## 7. When the client isn't allowed

Every server refuses differently:
- **MQTT 5:** a refused subscription gets reason code 0x87 (not
  authorized) in its SUBACK. QoS 0 publishes, which this plan uses, have
  no acknowledgement to carry a refusal.
- **MQTT 3.1.1:** SUBACK has only a general failure (0x80), and a refused
  publish can't be reported, so many servers close the connection instead.
- **AWS IoT Core** is said to close the connection on an unauthorized
  publish or subscribe. To check in milestone 3, for both MQTT versions.

**What the client needs:**
- Report every refusal to the application, with its reason code and
  reason string (MQTT-1).
- Never treat a refusal as a lost connection to retry at once. A device
  that publishes to a forbidden topic, is disconnected, reconnects and
  publishes again loops forever, at the cloud's cost. After a disconnect
  that follows a refused operation, back off as after a refused connection
  (architecture, section 4.4).
- Build its topics from the serial number in its certificate (ID-10), not
  from a separate setting: one less thing to configure wrong.

## 8. Testing it with the harness

- **Server:** Mosquitto with `require_certificate` and
  `use_identity_as_username`, so the IDevID's common name is the user
  name, and an ACL file:

  ```
  pattern write d2c/%u/#
  pattern read  c2d/%u/#
  ```

- **Cloud handler:** the test, with the harness's MQTT client subscribed to
  `d2c/+/register` and `d2c/+/config/+/ack`, answering as the test
  decides.
- **Devices:** tokens set up with `SoftToken.provision_idevid()` (harness
  0.4.0, TLS-10).
- **Cases:**
  - a device registers and gets its acknowledgement, then its
    configuration, and acknowledges each domain;
  - no acknowledgement: the device sends again with backoff, with the same
    request ID;
  - an acknowledgement for another request ID, or sent twice, changes
    nothing;
  - the registration is sent again after every reconnect;
  - an application publish before the acknowledgement fails at once, and
    nothing reaches the server; after a reconnect, it fails again until
    the new acknowledgement;
  - a configuration assigned while the device is connected arrives at
    once;
  - a domain with errors is refused whole, and nothing of it applied;
  - an unknown domain is refused;
  - a domain too large for the receive buffer is reported (MQTT-8);
  - a payload naming another serial number is refused by the cloud;
  - a device that publishes to another device's topic is refused, and the
    client reports it and backs off.

## 9. Questions

**Answered by the owner on 2026-12-08** (working assumptions):

| # | Question | Answer |
|---|---|---|
| 1 | Where does registration live? | An optional module on top of the public API. |
| 2 | The device's identity? | The subject serialNumber. A well-designed serial number encodes the device type too, so no product prefix is needed. |
| 3 | The topic layout? | `d2c/{serial}` and `c2d/{serial}`, without a prefix. |
| 4 | The trust domain? | One policy. The cloud must monitor for rogue devices and shut them out automatically. Can be changed later. |
| 5 | When to register? | On every connection. Optimize later if needed. |
| 6 | A pending state? | No. The registration is stored in the cloud's database, where a person or an automatic system assigns the device its configurations. |
| 7 | The payload format? | JSON, read with coreJSON. Reconsider if it shows limitations. |
| 8 | AWS IoT Core's behaviour on refusals | Later, in milestone 3. With one policy it matters less. |
| — | QoS for registration | QoS 0 with an acknowledgement from the cloud's handler after it has stored the registration. |

**Answered by the owner on 2026-12-08, second round** (working
assumptions):

| # | Question | Answer |
|---|---|---|
| 10 | Does the device keep its configuration across a restart? | Not in the first version, but it must be planned: resending every configuration costs too much traffic on many SIM data plans, above all for capable devices with many large configurations (section 6.3). |
| 11 | May the application publish before registration is acknowledged? | No. The device keeps its states apart and behaves as the state it is in, even where the server would allow more (section 4.4). |
| 12 | The sections' and domains' names and fields? | As proposed for now (sections 5.1 and 6.1). They may need to become more flexible later, for example with a hash of each configuration, so the cloud can compare what the device has with what it intends when there are many large configurations (section 6.3). |
| 13 | Forwarding from a local broker? | Not in the first version. It is a good example of a more complex optional module that capable devices may need, as the pattern is common. |
| 14 | The request ID? | Random. |

## 10. Next steps

1. ~~Write the answers as requirements.~~ Done on 2026-12-08: the owner
   accepted requirements.md section 4.10 (REG-1 to REG-12, CFG-1 to
   CFG-9), CONN-9, CLOUD-6, and the changes to CLOUD-2, ID-10, the scope
   and the terms.
2. ~~Design the client's public API and its modules.~~ Done on
   2026-12-08: [api-design.md](api-design.md), with the device–cloud
   contract in [api/](../api/).
3. ~~Build, test first, in the order of api-design.md, section 10, with
   the cases in section 8.~~ Done: released as 0.1.0 on 2026-12-12, and
   carried on since; api-design.md, section 10, is the index of every
   step.
