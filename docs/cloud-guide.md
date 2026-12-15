# The cloud side: a guide for the cloud's builders

A device with this client proves who it is with its IDevID, registers on
every connection, and takes its configuration from the cloud. That model
is safe only if the cloud does its part. This guide says what that is
(CLOUD-6).

It is for whoever builds the cloud's side: the MQTT server's access
policy, and the back end that handles registrations and sends
configuration. It covers authorization, the registration handler,
configuration, monitoring, the forwarder's traffic, and testing. The
messages and their schemas are in [asyncapi.yaml](../api/asyncapi.yaml),
and the reasons for the design in [client-plan.md](client-plan.md).

```
device ── mutual TLS, IDevID ── MQTT server ── back end ── device database
  d2c/{serial}/register        ──────────────▶ store, then acknowledge
  c2d/{serial}/register/ack    ◀──────────────
  c2d/{serial}/config/{domain} ◀────────────── what differs from the database
  d2c/{serial}/config/{domain}/ack ──────────▶ applied, or why not
```

## 1. What the cloud must do

| Must | Section | Why |
|---|---|---|
| Authorize by the identity in the certificate, never by the client ID or a payload | 2 | Otherwise one device can speak for another. |
| Tie the client ID to that identity | 2 | Otherwise one device can take another's client ID and push it off. |
| Acknowledge a registration only after storing it | 3 | The device stops resending on the acknowledgement. |
| Handle a resent registration idempotently | 3 | Registrations and their acknowledgements are QoS 0 and resent. |
| Keep each configuration domain within the size the device reports | 4 | A message too large for the device is lost, and resending it doesn't help (CFG-9). |
| Monitor for unknown or misbehaving devices, and shut them out automatically | 5 | One policy lets any device with a valid IDevID publish in its own namespace. |

## 2. Identity and authorization

**The identity is the IDevID's subject serialNumber.** The device reads it
from its certificate and uses it in its topics, `d2c/{serial}/...` and
`c2d/{serial}/...`, and by default as its client ID (REG-2, ID-10). The
server must check both against the certificate, never trust them.

**One policy for every device.** A device may publish under its own
`d2c/{serial}/` and subscribe and receive under its own `c2d/{serial}/`,
registered or not. Nothing else. On AWS IoT Core, attached to the
manufacturer's CA or by the JITR function to each certificate:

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

The `Connect` statement is what ties the client ID to the identity.

**On Mosquitto,** which can't read the serialNumber, the IDevID's common
name must be the serial number. The system tests run this way:

```
require_certificate true
use_identity_as_username true
use_username_as_clientid true
acl_file acl
```

```
pattern write d2c/%u/#
pattern read c2d/%u/#
user cloud
topic readwrite #
```

`use_username_as_clientid` ties the client ID to the identity; without
it, a device could connect with another's client ID and push it off. The
system tests leave that line out; a real server needs it.

**What a refusal does to the device.** A refused subscription (SUBACK
0x87 or 0x80), a refused QoS 1 publish (PUBACK), a refused connection, or
a DISCONNECT with a reason code that retrying won't fix makes the device
wait a long delay before it connects again: 10 minutes by default
(CONN-9). So send a reason code when you refuse. A server that just closes
the connection, as AWS IoT Core is said to do on an unauthorized publish,
looks like a lost connection, and the device reconnects at its normal
backoff. Section 5 watches for that loop.

## 3. The registration handler

On every connection the device subscribes, then publishes its
registration to `d2c/{serial}/register`, with QoS 0
([register.schema.json](../api/schemas/register.schema.json)):

```json
{
  "v": 1,
  "req": "9c1f2a07",
  "serial": "SX100-000300",
  "client": { "version": "0.1.0", "mqtt": "5", "tls": "1.3", "max_packet": 1024 },
  "platform": { "model": "sensor-x", "fw": "1.2.0", "boot": { "count": 17, "reason": "watchdog" } },
  "app": { "version": "0.4.1" },
  "config": { "debug": "0", "mqtt": "0", "telemetry": "0" }
}
```

Until it has the acknowledgement, the device sends nothing else: no
telemetry, no configuration acknowledgements, no forwarded messages
(REG-8). One exception: a QoS 1 message the device published on an
earlier connection, while registered, and that wasn't acknowledged, comes
again as soon as the session resumes (architecture, R-16). Accept it.

**The handler:**

1. **Take the identity from the connection,** from the topic's `{serial}`
   that the policy has already checked, never from the payload.
2. **Cross-check `serial`.** If it doesn't match the topic, refuse, and
   raise an alarm: the device's firmware or certificate is wrong.
3. **Store the registration,** keyed by serial number and `req`.
4. **Then acknowledge** on `c2d/{serial}/register/ack`, with QoS 0 and the
   same `req`
   ([register-ack.schema.json](../api/schemas/register-ack.schema.json)):

   ```json
   { "v": 1, "req": "9c1f2a07", "result": "stored", "time": "2026-12-11T10:00:00Z" }
   ```

**Idempotent.** If the acknowledgement is lost, the device sends the same
registration again with the same `req`: 10 seconds after the first, then
with backoff, up to 5 minutes apart. A resend stores nothing new and gets
the same answer. A new connection brings a new `req`, so a new `req` from
the same device is a new registration, not a duplicate.

**`req` must match.** The device ignores an acknowledgement with another
`req`, or a second one for the same `req` (REG-7). Always echo the `req`
you got.

**`time`** is optional, in UTC, in exactly the form above. The device may
use it before it has SNTP, but never to check the server's certificate.

**Refusing.** `"result": "refused"`, with a `reason` for logs. The device
reports it to its application, stops registering on this connection, and
waits the long delay before registering on a later one (REG-6). It stays
connected but sends nothing else. Refuse a device you don't want to
serve; shut it out (section 5) if it shouldn't connect at all.

**There is no pending state.** Acknowledge every registration you've
stored, even for a device nobody has assigned a role yet. The device
learns its role when its configuration arrives.

## 4. Configuration

The cloud configures the device in **domains**: a name, a version and a
JSON object each. The client owns `debug` and `mqtt`, the forwarder
`fwd`, and the application the rest. Each is sent on
`c2d/{serial}/config/{domain}`
([config-domain.schema.json](../api/schemas/simple/config-domain.schema.json)),
and the device answers on `d2c/{serial}/config/{domain}/ack`
([config-ack.schema.json](../api/schemas/simple/config-ack.schema.json)):

```json
{ "v": 1, "version": "3", "settings": { "keep_alive_s": 300 } }
```

```json
{ "v": 1, "version": "3", "result": "applied_next_connection" }
```

**You are authoritative** (CFG-10). A domain that controls capabilities,
what sends data or acts, starts with them off: `fwd` (the forwarder's
rules) and the application's, such as the reference application's
`telemetry`. The device does nothing with them until you send the domain.
Send it complete: a setting you leave out is off, not a default. So you
never need to know a firmware's defaults. The client's own `debug` and
`mqtt` are parameters, with no "off". They start at built-in values:

| Domain | Built-in values |
|---|---|
| `mqtt` | The keep-alive the application sets (the reference application: 60 s); reconnect backoff from 1 s to 60 s; 10 minutes after a refusal (CONN-9). A product may change them at build time, and documents its own. |
| `debug` | Every module at the most detailed level the device was built with (`IOTC_LOG_LEVEL`: `debug` by default; LOG-3). A product may build with less, and documents its own. |

**What to send, and when.** The registration's `config` section gives the
version of each domain the device has. After storing the registration and
sending `stored`, send every domain whose version differs from the
database's. Send a domain assigned later at once if the device is
connected; otherwise its next registration brings it. The device asks for
nothing.

- **Versions are opaque strings,** compared for equality only, up to 64
  characters of `A-Z a-z 0-9 . _ : + = -`. A counter works; a hash of the
  content may come later (CFG-7).
- **"0" means none:** the device has no configuration of that domain from
  you. Its capabilities are off, or its parameters at their built-in
  values. A device that keeps its configuration
  (CFG-6; on Linux, the application gives the client a directory for it)
  reports the versions it kept after a restart, every domain but `debug`,
  which is never kept. One that doesn't reports "0" for every domain
  after every boot, and you send them all again (CFG-5). Plan the
  traffic for that. A kept domain that fails its check at start is
  dropped, and reported as "0".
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
can't read is ignored without an answer, as is one too large for it (see
below). Resending it won't help. Validate every domain against its schema
before you send it, and give up after a few resends with an alarm.

**Size (CFG-9).** A domain must fit the device's receive buffer, whose
size the registration gives as `client.max_packet`: 1,024 bytes in the
default build, about 17 KiB in the forwarder's. The limit is for the whole
MQTT packet, so leave room for the topic and some 10 bytes of header.
The device drops a larger message and reports it locally, so the cloud
never hears of it. Check the size before sending, and split what doesn't
fit into more domains.

**The client's domains:**
- `debug`: log levels by module
  ([debug.schema.json](../api/schemas/simple/domains/debug.schema.json)).
  A level more detailed than the device's build kept logs what the build
  kept.
- `mqtt`: the keep-alive and the reconnect backoff
  ([mqtt.schema.json](../api/schemas/simple/domains/mqtt.schema.json)), from the
  next connection.
- `fwd`: the forwarder's rules
  ([fwd-rules.schema.json](../api/schemas/fwd-rules.schema.json)); section 6.

## 5. Monitoring, and shutting devices out

One policy means any device with a valid IDevID can connect and publish
in its own namespace, registered or not, known or not. That keeps the
device simple, and moves the burden here. **The system isn't safe without
this monitoring.** Watch for:

- **Unknown devices:** a serial number the device database doesn't
  expect, or one whose registration you refuse.
- **A serial mismatch** between a registration and its topic (section 3).
- **Clones:** two connections with one identity, which take the session
  from each other. With MQTT 5 each then waits the long delay. With
  MQTT 3.1.1 each waits it after the third connection closed within
  10 s (architecture, R-17), so a pair still connects about twelve
  times an hour. On AWS IoT Core, the lifecycle events show
  them as disconnects for `DUPLICATE_CLIENTID`.
- **Traffic before registration,** other than a resumed session's QoS 1
  (section 3).
- **Rates and sizes** beyond what the device's role explains.
- **Repeated refusals,** of registrations or of domains, and devices that
  reconnect again and again.

**Shut such a device out automatically:** detach its policy, deactivate or
revoke its certificate, or block its serial number. An IDevID lasts the
device's life and the device can't replace it, so a shut-out device stays
out until someone lets it in again.

Data from a device the database doesn't know, or doesn't know yet, should
be ignored by the back end, not trusted.

## 6. The forwarder's traffic

A Linux device with the forwarding module also carries messages for
programs on the device ([forwarder-guide.md](forwarder-guide.md)):

- **Up:** `d2c/{serial}/fwd/...`, at the local publisher's QoS (QoS 2
  becomes 1). The payloads are the local programs', untouched.
- **Down:** the device subscribes to `c2d/{serial}/fwd/#` with QoS 1. A
  message there goes to the local broker by the rules.
- **Duplicates up.** A QoS 1 message may arrive twice, after a crash or a
  restart of the forwarder: up to its window, 16 by default. Make the
  handlers of forwarded topics tolerate a resend, for example by an ID in
  the payload.
- **Rate.** The forwarder keeps under the cloud profile's publish rate,
  100 a second on AWS IoT Core, or less if the integrator set its share.
  The application's own publishes share the same limit.
- **Rules from the cloud,** in the `fwd` domain. A set is checked whole;
  a refused set's `reason` says what is wrong, such as `fwd: two rules can
  match one topic`, and the old set stays in use. The rules can't reach outside the namespaces the
  integrator set on the device. The domain has to fit `client.max_packet`
  like any other: in the forwarder's build that is about 17 KiB, which
  fits 64 short rules but only about 30 with very long topics.

## 7. Testing the cloud against the device

- **iotc-ref,** the client's reference application, runs on Linux with a
  SoftHSM2 token and registers, takes configuration, and with
  `--forwarder` forwards ([README](../README.md)).
- **The system tests** play the cloud's side in
  [`tests/system/conftest.py`](../tests/system/conftest.py)
  (`CloudHandler`), with Mosquitto and the ACL in section 2. Every message
  both ways is checked against its schema. It is a small reference for
  the handler.
- **The schemas** in [`api/schemas/`](../api/schemas/) are the contract.
  Validate what you send against them, and what you receive.
