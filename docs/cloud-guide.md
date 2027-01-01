# The cloud side: a guide for the cloud's builders

A device with this client proves who it is with its IDevID, registers on
every connection, and takes its configuration from the cloud. That model
is safe only if the cloud does its part. This guide says what that is
(CLOUD-6, CLOUD-7).

It is for whoever builds the cloud's side: the MQTT server's access
policy, and the back end that handles registrations and sends
configuration. It covers authorization, the registration handler,
configuration, monitoring, holding and shutting devices out, the
forwarder's traffic, messages to the device after a reconnect, why nothing done remotely may be
irreversible, and testing. The
messages and their schemas are in [asyncapi.yaml](../api/asyncapi.yaml),
what every device shares, and
[asyncapi-recon.yaml](../api/asyncapi-recon.yaml), the configuration.
The reasons for the design are in [client-plan.md](client-plan.md) and
[config-reconciliation.md](config-reconciliation.md).

Configuration here is the reconciled model, the client's default. The
simple model, kept for teaching, has its cloud's side in
[config-simple.md](config-simple.md), section 4.

```
device ── mutual TLS, IDevID ── MQTT server ── back end ── device database
  d2c/{serial}/register        ──────────────▶ store, then acknowledge
  c2d/{serial}/register/ack    ◀──────────────
  d2c/{serial}/cfg/state       ──────────────▶ store, acknowledge, compare
  c2d/{serial}/cfg/state/ack   ◀──────────────
  c2d/{serial}/cfg/change      ◀────────────── what differs from what you want
  d2c/{serial}/cfg/state       ──────────────▶ the domain, changed or not
```

## 1. What the cloud must do

| Must | Section | Why |
|---|---|---|
| Authorize by the identity in the certificate, never by the client ID or a payload | 2 | Otherwise one device can speak for another. |
| Tie the client ID to that identity | 2 | Otherwise one device can take another's client ID and push it off. |
| Keep the back end's client IDs apart from the devices' | 2 | Otherwise a device with your back end's name in its certificate pushes it off the broker. |
| Acknowledge a registration only after storing it | 3 | The device stops resending on the acknowledgement. |
| Handle a resent registration idempotently | 3 | Registrations and their acknowledgements are QoS 0 and resent. |
| Keep every device limited at the broker until you release it | 2, 5 | The device's gate is its own software, and its software is what you can't yet vouch for. |
| Release a device, at the broker and in its registration's answer, only with more authority than a configuration change takes | 3, 5 | Otherwise whoever sent a bad configuration can also release it. |
| Send a device away at the broker, not with a refused registration | 3, 5 | A refused registration only stops the device; it stays connected and asks again. |
| Acknowledge a state report only after storing it | 4 | The device stops resending on the acknowledgement. |
| Judge a change by the device's state, never by an answer | 4 | Changes and reports are QoS 0, and may be lost or late. |
| Keep each domain within the limits the device announces | 4 | A message too large for the device is lost, and resending it doesn't help (RCN-17). |
| Change a domain only so often, and show your operator each change that a connected device hasn't taken | 4 | The device drops one too many without an answer, to spare its flash (CMD-4). Nobody should have to guess why it doesn't comply. |
| Limit how many changes each user and service can make, to all devices together | 4 | A device protects only itself. A wrong change to the whole fleet is yours to slow down, so that somebody has time to stop it. |
| Allow `d2c/{serial}/health` in the limited policy before any device sends it | 2, 5 | A held device's report is what you need most. A refused one is lost, and can cost the device its connection. |
| Monitor for unknown or misbehaving devices, and shut them out automatically | 5 | Any device with a valid IDevID can connect, register and report its configuration. |
| Deauthorize rather than revoke, and end the connection of a device you hold or deauthorize | 5, 8 | A revoked IDevID can never be let in again, and a changed authorization ends nothing by itself. |
| Give the server certificates that live for weeks, with a new key at each renewal | 2 | The device doesn't check whether a server's certificate is revoked (TLS-11): a stolen one works until it expires. |
| Hold, release or shut out many devices in batches | 5 | A device whose stable connection ends tries again within a second. |
| Refuse with a reason code or a TLS alert, never by just closing the connection | 2 | A silent close looks like a lost connection, and the device tries again up to every minute. |
| Expect a reply to each command, and send it again with the same ID if none comes | 7 | Just after a reconnect, a message to the device can be lost even at QoS 1. With a new ID it would be a second command. |
| Limit how many commands and orders each user and service can send, to one device and to all of them | 7 | A device limits what it obeys, but a flood to the whole fleet is yours to stop. |
| Send commands only after answering the connection's registration `stored`, each with an expiry | 7 | The device drops what arrives before, such as what the broker queued while it was away (REG-15). |
| Send maintenance for a held device on its own topic, with more authority than a command takes | 7, 8 | Maintenance passes a hold; whoever may send it could otherwise undo what the hold stops. |
| Never do anything remotely that can't be undone, or that ends remote access for good | 8 | An attacker who takes over the cloud's operations will use every such capability against the fleet. |

## 2. Identity and authorization

**The identity is the IDevID's subject serialNumber.** The device reads it
from its certificate and uses it in its topics, `d2c/{serial}/...` and
`c2d/{serial}/...`, and by default as its client ID (REG-2, ID-10). The
server must check both against the certificate, never trust them.

**Two policies: limited, and released.** Every device is limited
until you release it (section 5): it may register, take its
configuration and maintenance, and say how it is, and nothing else. Released, it may use
the rest of its own namespace. Never anything outside it.

| The device may | Limited | Released, in addition |
|---|---|---|
| Publish | `d2c/{serial}/register`, `d2c/{serial}/cfg/...`, `d2c/{serial}/health` (section 5), and `d2c/{serial}/fw/get` if it reads its updates over MQTT (section 7) | everything under `d2c/{serial}/` |
| Subscribe | under `c2d/{serial}/` | — |
| Receive | `c2d/{serial}/register/ack`, `c2d/{serial}/cfg/...`, `c2d/{serial}/maint`, and `c2d/{serial}/fw/...` likewise | everything under `c2d/{serial}/` |

**Why limited by default:** the device's gate (section 3) is its own
software, and a device with old or unknown software is exactly the one
you can't vouch for. An untested combination of firmware and
configuration can do damage by accident, and a compromised device
ignores its gate. The broker's limit doesn't depend on the device.

**Keep the right to subscribe in both,** and narrow only what reaches
the device. Then the application's subscriptions are never refused,
and a release needs no new subscription. Where the broker doesn't
separate subscribing from receiving (EMQX), a limited device can
subscribe to all of `c2d/{serial}/`: send a device you haven't released
nothing but configuration and maintenance, as section 7 asks anyway.

**On AWS IoT Core,** the limited policy, attached to the manufacturer's
CA or by the JITR function to each certificate:

```json
{ "Effect": "Allow", "Action": "iot:Connect",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:client/${iot:Certificate.Subject.SerialNumber}" },
{ "Effect": "Allow", "Action": "iot:Publish",
  "Resource": [ "arn:aws:iot:REGION:ACCOUNT:topic/d2c/${iot:Certificate.Subject.SerialNumber}/register",
                "arn:aws:iot:REGION:ACCOUNT:topic/d2c/${iot:Certificate.Subject.SerialNumber}/cfg/*",
                "arn:aws:iot:REGION:ACCOUNT:topic/d2c/${iot:Certificate.Subject.SerialNumber}/health",
                "arn:aws:iot:REGION:ACCOUNT:topic/d2c/${iot:Certificate.Subject.SerialNumber}/fw/get" ] },
{ "Effect": "Allow", "Action": "iot:Subscribe",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:topicfilter/c2d/${iot:Certificate.Subject.SerialNumber}/*" },
{ "Effect": "Allow", "Action": "iot:Receive",
  "Resource": [ "arn:aws:iot:REGION:ACCOUNT:topic/c2d/${iot:Certificate.Subject.SerialNumber}/register/ack",
                "arn:aws:iot:REGION:ACCOUNT:topic/c2d/${iot:Certificate.Subject.SerialNumber}/cfg/*",
                "arn:aws:iot:REGION:ACCOUNT:topic/c2d/${iot:Certificate.Subject.SerialNumber}/maint",
                "arn:aws:iot:REGION:ACCOUNT:topic/c2d/${iot:Certificate.Subject.SerialNumber}/fw/*" ] }
```

The `Connect` statement is what ties the client ID to the identity. The
released policy is attached to a thing group, such as `released`, that
you add a device to when you release it, and remove it from when you
hold it again:

```json
{ "Effect": "Allow", "Action": "iot:Publish",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:topic/d2c/${iot:Certificate.Subject.SerialNumber}/*" },
{ "Effect": "Allow", "Action": "iot:Receive",
  "Resource": "arn:aws:iot:REGION:ACCOUNT:topic/c2d/${iot:Certificate.Subject.SerialNumber}/*" }
```

A thing group's policy applies only where the client ID and the thing
name match ([AWS IoT Core policies](https://docs.aws.amazon.com/iot/latest/developerguide/iot-policies.html)),
so name each thing by its serial number. Policies add up, and an
explicit deny in any of them overrides every allow: keep denies out of
the limited policy, or no release can widen it.

**On Mosquitto,** which can't read the serialNumber, the IDevID's common
name must be the serial number:

```
require_certificate true
use_identity_as_username true
use_username_as_clientid true
acl_file acl
```

```
# Limited: every device.
pattern write d2c/%u/register
pattern write d2c/%u/cfg/#
pattern write d2c/%u/health
pattern write d2c/%u/fw/get
pattern read c2d/%u/register/ack
pattern read c2d/%u/cfg/#
pattern read c2d/%u/maint
pattern read c2d/%u/fw/#

user cloud
topic readwrite #

# Released: one block for each device.
user SX100-000300
topic write d2c/SX100-000300/#
topic read c2d/SX100-000300/#
```

The `pattern` lines apply to every device, and a device's own block
adds to them. Mosquitto grants a subscription anywhere in the
namespace, and checks `read` at each message. To release or hold a
device, rewrite the file and send Mosquitto SIGHUP (section 5).

`use_username_as_clientid` ties the client ID to the identity; without
it, a device could connect with another's client ID and push it off. The
system tests leave that line out, and release every device with a
`pattern`; a real server needs both the line and the limit.

**What a refusal does to the device.** A refused subscription (SUBACK
0x87 or 0x80), a refused QoS 1 publish (PUBACK), a refused connection, a
DISCONNECT with a reason code that retrying won't fix, or a fatal TLS
alert that refuses the device's certificate or access (such as
`unknown_ca`, `certificate_revoked` or `access_denied`) makes the device
wait a long delay before it connects again: up to 10 minutes by
default, doubling with each refusal in a row up to 6 hours, and never
more than a day (CONN-9, CONN-10). One exception: a DISCONNECT for an
administrative action (0x98), which is how a broker such as EMQX ends
a connection it was told to end, is retried at the normal backoff, as
it follows a hold or a release as often as a deauthorization; a
deauthorized device is then refused at its next CONNACK, and waits
from there (section 5).

**So refuse with a reason code or a TLS alert, never by just closing
the connection.** A server that just closes it, as AWS IoT Core is said
to do on an unauthorized publish, or that drops a handshake without an
alert, looks like a lost connection or a slow network, and the device
tries again at its normal backoff, up to every minute. It can't treat
such closes as refusals: a slow link or an overloaded server causes
them too ([cloud-interop.md](cloud-interop.md), question 11). Mosquitto
and EMQX both send an alert, `unknown_ca`, for a device whose
certificate they don't trust. Section 5 watches for the loop a silent
close causes.

**Keep your back end's client IDs apart from the devices'.** A client ID
is one session in the whole broker, whichever listener or CA the client
came through. If the ID is the certificate's name, a device whose
certificate has your back end's name takes over its session and pushes it
off, again and again, without any right to publish or subscribe. The
manufacturer's CA decides those names, not you. So let the broker put a
prefix of its own before each ID, a different one for each listener, or
refuse a device whose name isn't a serial number of yours. On EMQX, a
listener's zone does it with `clientid_override`; the
[demo cloud](https://github.com/mmikki/lean-iot-cloud-demo) has such a
configuration, and a test for it. Topics still go by the serial number,
so the device needs no change.

### The server's own certificate

**The device doesn't check whether the server's certificate is revoked**
(TLS-11). It checks the chain to a CA it trusts, the dates, and the host
name, or one of the names that the product was given instead (TLS-12). So whoever has the server's private key, and controls the network
a device is on, can pose as your cloud until the certificate expires.
How long that lasts is your choice:

- **Let the certificate live for weeks, not years.** With a CA of your
  own, 30 days, renewed after 20, leaves 10 days to repair a renewal
  that fails. Public CAs may issue for 200 days at most in 2026, and for
  47 from March 2029.
- **Renew by machine, with a new key each time.** A renewal that keeps
  the key gives a stolen key another lifetime.
- **Watch the expiry date.** An expired certificate keeps the whole fleet
  away until it is replaced. The devices come back by themselves then.
- **Have the devices know the time.** One that doesn't takes the date its
  firmware was built, and so accepts a certificate that expired after
  that. Plain SNTP isn't protected: whoever controls the network can set
  a device's clock back too.

**If a server's key is stolen,** replace the certificate and the key at
once, on every node, and have the CA revoke the old one, for other
clients that check. The devices accept the old one until it expires.
Commands you didn't send, and devices that connect to you less than they
should, are signs that someone uses it.

**If the CA's key is stolen,** the CA must leave the devices, which takes
a firmware or system update that no longer trusts it. So give the devices
a second CA from the start, kept apart from the first (TLS-7): the server
moves to it, and the update reaches the devices over a connection that
the thief can't imitate once it is installed.

- **Keep the CAs inside what an update signs and replaces:** the firmware's
  image, or the read-only system of a Linux device. Then the version that a
  device registers with tells you which CAs it trusts, and who still trusts
  the stolen one. CAs in a device's settings tell you nothing, and no update
  removes them ([maintenance-guide.md](maintenance-guide.md), section 10).
- **Move the server first, then send the update.** In the other order the new
  version can't connect, and goes back by itself.
- **Mark the update as a security fix,** so that the old version, which still
  trusts the stolen CA, can't come back.
- **Until then a device believes the thief too,** who can hold it and keep the
  update from it. So do it soon, and look for devices that stay away.

## 3. The registration handler

On every connection the device subscribes, then publishes its
registration to `d2c/{serial}/register`, with QoS 0
([register.schema.json](../api/schemas/register.schema.json)):

```json
{
  "v": 1,
  "req": "9c1f2a07",
  "serial": "SX100-000300",
  "client": { "version": "0.12.0", "mqtt": "5", "tls": "1.3", "max_packet": 1024 },
  "platform": { "model": "sensor-x", "fw": "1.2.0", "boot": { "count": 17, "reason": "watchdog" } },
  "app": { "version": "0.4.1" },
  "config": { "model": "recon", "domains": 16, "domain_bytes": 512, "local_edits": true,
              "audit_events": 32, "max_packet": 1920,
              "state": "a1a061e3e9e25c1f9ffc19c037de3299" }
}
```

`config` names the device's configuration model and its build's limits
(RCN-4, RCN-17): keep them with the registration, as section 4 needs
them. A device in the simple model has the versions of its domains
there instead ([config-simple.md](config-simple.md)).

`state` is a digest of every domain the device keeps: the first 16
bytes of the SHA-256 of the deterministic CBOR map of each domain's name
to its schema and content hash, `{name: [schema, hash]}`, the same
values its full report carries (section 4). Compute the same over what
you intend for the device, and compare. The example is a device with
two domains, `debug` and `mqtt`, both at schema 1 and empty (`a0`):

```text
a2                                         map, 2 entries, keys in deterministic order
  64 6d717474                              "mqtt"
  82 01 50 c19a797fa1fd590cd2e5b42d1cf5f246  [1, hash of a0]
  65 6465627567                            "debug"
  82 01 50 c19a797fa1fd590cd2e5b42d1cf5f246  [1, hash of a0]
SHA-256, first 16 bytes:                   a1a061e3e9e25c1f9ffc19c037de3299
```

A device built before `state` was added (api-design.md, section 29)
leaves it out: compare its full report instead.

Until the answer is `stored`, the device's gate is shut, both ways: no
telemetry, no application messages, no forwarded messages
(REG-8), and nothing it receives on those topics reaches the
application or the forwarder (REG-15, section 7). Only its
configuration model's messages pass, and they wait for an answer,
`stored` or `hold`. A QoS 1 message from an earlier connection that
wasn't acknowledged waits as well: it comes after `stored`, before anything
new, however long the device was held. So a message can be old when it
arrives. Give those that must not be an expiry, or a time of their own.

**Devices of release 0.7.0 and earlier** don't wait with such a message.
They send it right after the registration, before your answer. If you have
held the device in the meantime, what happens depends on your server:

| The server | What happens | What to do |
|---|---|---|
| Refuses it: Mosquitto and EMQX, with MQTT 5 | The message is lost, and the device's application is told | Don't take this one refusal for an attack. Leave the connection up for a minute: a device that loses it sooner waits its long delay (section 2) |
| Acknowledges it, and drops it: Mosquitto with MQTT 3.1.1 | The message is lost, and nobody is told | Count what is dropped, if your server can |
| Closes the connection, as AWS IoT Core is said to do | The device sends it again on the next connection, which ends too, until the message expires or the device restarts. Nothing can be repaired in between | Update these devices before you use such a server, or build them with clean sessions: the message then fails instead |

A server of your own can acknowledge it, drop it and count it, as
[lean-iot-gateway](https://github.com/mmikki/lean-iot-gateway) does.

**The handler:**

1. **Take the identity from the connection,** from the topic's `{serial}`
   that the policy has already checked, never from the payload.
2. **Cross-check `serial`.** If it doesn't match the topic, refuse, and
   raise an alarm: the device's firmware or certificate is wrong.
3. **Store the registration,** keyed by serial number and `req`.
4. **Then answer** on `c2d/{serial}/register/ack`, with QoS 0 and the
   same `req`
   ([register-ack.schema.json](../api/schemas/register-ack.schema.json)):

   ```json
   { "v": 1, "req": "9c1f2a07", "result": "stored", "time": "2026-12-11T10:00:00Z" }
   ```

**The answer is your current word** on the connection's registration:

| Answer | The device |
|---|---|
| `stored` | Registered: its gate opens |
| `hold` | Held: connected, its gate shut; its configuration model reports, takes changes and answers fetches (REG-13) |
| `refused` | Not served: connected, its gate shut, the application told your `reason` (REG-6) |

**Idempotent, and asked again.** The device sends the same registration,
with the same `req`, until the answer is `stored`: 10 seconds after the
first, then with backoff, up to 5 minutes apart, whatever you answered
meanwhile (REG-14). A resend stores nothing new; answer it with your
current word, which may have changed since. A new connection brings a
new `req`, so a new `req` from the same device is a new registration,
not a duplicate.

**`req` must match.** The device ignores an answer with another `req`,
or the same word again (REG-7). A different word on the same `req`
replaces the earlier one: `hold` after `stored` shuts the gate again.
Always echo the `req` you got.

**`time`** is optional, in UTC, in exactly the form above. The device may
use it before it has SNTP, but never to check the server's certificate.

**Holding.** `"result": "hold"`, with an optional `reason`. Hold a
device whose `state` isn't what you intend, such as one that was offline
through a change: answer `hold`, take its full report, send what differs
(section 4), and answer `stored` once its reports show it right. A
device in sync gets `stored` at once, with no extra round trip.
Holding is optional: a cloud that never holds sees no change but the
new field.

**Holding and releasing go with the broker's policy** (section 5):
answer `stored` only once the device is released there, and narrow the
policy again when you hold it. Hold a fleet to stop a bad
configuration, whether sent by mistake or by an attacker with an
operator's credentials: hold the devices at the broker, ending their
connections where the broker doesn't apply the change to them, answer
each new registration `hold`, send the right configuration or
firmware, then release them, in batches. Prefer a new connection to a
`hold` sent on a live one: the device takes that too, but you can't
tell that it arrived. **Releasing must take more authority than
changing a configuration does,** such as another role, a second
person, or a signed configuration: otherwise whoever sent the bad
configuration can release it too. A release that widens the broker's
policy is made where identities are managed, which is the place for
that authority.

The application decides what being held means for the product, such
as a safe state for actuators; the client can't know. While held, a
device takes only its configuration and, if its application asks for
it, maintenance on `c2d/{serial}/maint` (section 7): a software update
or a restart for a device held because it runs the wrong software.

**Refusing.** `"result": "refused"`, with a `reason` for logs. The
device tells its application, keeps its gate shut, stays connected,
and asks again as above. Refuse a device you won't serve. **A refused
registration doesn't send a device away,** nor start a wait: a message
on a topic is the weakest authority you have, and anyone who could
publish it could otherwise silence a fleet. To send a device away,
shut it out at the broker (section 5): the device then waits longer
each time (CONN-10).

**Don't hold for want of a role.** Release a device nobody has
assigned a role yet, and answer `stored`: its capabilities are off
until its configuration arrives (section 4).

**Devices built before `hold`** (api-design.md, section 29) ignore
`hold` as invalid and go on asking with the gate shut: held, but their
application isn't told. On `refused` they stop asking on that
connection, and wait their `refused_ms` before registering on a later
one.

## 4. Configuration

The device's configuration is in **domains**, each a name, a schema
version and a content, a CBOR map. The client owns `debug` and `mqtt`,
the forwarder `fwd`, and the application the rest. The device and the
cloud agree on each domain by its **state**: its schema, the content's
hash, and two counts, `n`, the cloud's changes it has applied, and `e`,
the local edits since. [config-reconciliation.md](config-reconciliation.md)
has the whole model; this section is what your back end must do. The
PoC's cloud, [poc/config-reconciliation/cloud.py](../poc/config-reconciliation/cloud.py),
does all of it, and the system tests run the device against it.

**The messages** are deterministic CBOR (RFC 8949, section 4.2.1), QoS
0, on `d2c/{serial}/cfg/<type>` and `c2d/{serial}/cfg/<type>`
([asyncapi-recon.yaml](../api/asyncapi-recon.yaml), schemas in
[api/schemas/recon/](../api/schemas/recon/)). Every payload you send must
be deterministic: the device checks it, and hashes contents as they
are.

**The report.** Once registered on a connection, the device sends a full
report on `cfg/state`: every domain's state. After a change or a local
edit it sends a report of the domains that changed. It sends a report
again, under a new `seq`, until you acknowledge it on `cfg/state/ack`
with that `seq` and the report's `life`. Acknowledge only once you have
stored it; acknowledge one you already stored, or one older than it,
too.

- **Apply a domain's entry only if its `seq` is newer** than the last
  you applied for that domain: MQTT may deliver a late copy of an old
  report.
- **`life`** names the device's storage. A device whose storage was
  reset, replaced or lost takes a new one, and its `seq` start again.
  At a `life` you haven't seen, forget the device's report and audit
  numbers and take its full report as it is; a message of a `life` you
  have seen before, but not the latest, is a late copy: drop it. Keep
  every life you've seen per device, or at least the last few.

**You are authoritative** (RCN-21). A domain that controls capabilities,
what sends data or acts, such as `fwd` or the application's telemetry,
starts with the empty content, the empty map: off. You enable what you
want by sending the content complete; a setting you leave out is off,
not a default. So you never need to know a firmware's defaults. The
client's own `debug` and `mqtt` are parameters, with no "off": what
their content leaves out is the client's built-in value:

| Domain | Built-in values |
|---|---|
| `mqtt` | The keep-alive the application sets (the reference application: 300 s; [health-report.md](health-report.md), section 7, says why); reconnect backoff from 1 s to 60 s; after a refusal, from 10 minutes, doubling with each refusal in a row up to 6 hours (CONN-9, CONN-10). A product may change them at build time, and documents its own. |
| `debug` | Every module at the most detailed level the device was built with (`IOTC_LOG_LEVEL`: `debug` by default; LOG-3). A product may build with less, and documents its own. |

**Changing a domain.** Compare each reported state with what you want.
Where they differ, send a change on `cfg/change`: the domain, its schema,
your next change number `n` for it, the counts `expect` you believe the
device has, `[n, e]`, and the new content. The device applies it only if
the domain is at `expect`, in that schema, and the application finds the
content valid. Either way it answers with a report of the domain.

- **Judge by the state, not by an answer** (design, 2.5). A report whose
  `n` is your change's says it is applied. A report still at the counts
  you expected says it is on its way: while the device is connected,
  send the change again, as it was, on a timer. A connection's full
  report still at those counts means it was lost: send it anew.
- **`rejected`** in a report is the number of a change the device
  refused for itself: content not valid for it, or a rebase whose hash
  isn't its content. Don't send it again. Drop it as the domain's desired
  content, raise an alarm, and let someone decide: your tooling sent a
  bad change.
- **`rejected` in a domain's entry** is the number of a change the
  device applied and then took back: its `mqtt` content kept it from
  being answered, so it went back to the content before, or to its
  initial content at `n` 0 (design, 2.5). Treat it as above, even for a
  change you saw applied: hold the domain, alarm, let someone decide.
  **Never send the same content again by itself:** the device would
  fall back again. The entry carries it until your next change is
  applied, so take it once.
- **Any other state** means the device has moved: if `e > 0`, a
  technician edited it locally, and your change met theirs. That is a
  **conflict**; decide again from the state, through your configuration
  management agent (design, 2.6): adopt the local content with a rebase,
  revert it, or replace it.
- **A content you don't have.** A report may name a hash you haven't
  stored, after a local edit, or after a device moved from another
  cloud. Ask for it on `cfg/fetch`, and the device answers on
  `cfg/content`, or with its state if it has moved on.
- **Local edits' audit.** A device that allows local edits sends their
  events on `cfg/audit` until you acknowledge them on `cfg/audit/ack`,
  with the message's `life`, once stored (RCN-16). Its `lost` counts
  the events it couldn't send: those its full queue dropped, and those
  storage damaged.

**How often** (CMD-4). Each change wears the device's flash, so the device
takes 20 changes of a domain at once, and then one each 10 minutes. It drops
one too many **without an answer**, and takes it when you send it again on
your timer. (This is so since release 0.11.0; a product may have other
numbers, and a forwarder's build takes 100, then one a minute.) Your operator must never
have to guess why a device doesn't do what it was told:

- **Keep a lower limit of your own,** such as 15 changes at once for each
  device and domain, then one each 10 minutes. Refuse what is over before
  you send it, and say until when. Then nobody meets the device's limit in
  normal work.
- **Limit what each user and service changes on all devices together,** as you
  do for commands (section 7). A wrong change to a large fleet reaches each
  device only once, so no device's limit stops it. The
  [demo cloud](https://github.com/mmikki/lean-iot-cloud-demo) lets a person make
  60 changes in 10 minutes, and [lean-iot-gateway](https://github.com/mmikki/lean-iot-gateway)
  lets a service send 1,000 at once, then 10 a second. Take what your fleet needs.
  - Tell somebody else when a user or service wants more: it may be a script
    with a fault, or a stolen password.
  - Don't count the same change sent again until the device has it. And don't
    limit the acknowledgements to all devices together: after an outage every
    device needs its own.
  - Keep the way to off open. For a large fleet, change a few devices first.
- **Show which changes aren't on the device yet, and since when.** Raise an
  alarm if a connected device hasn't taken one for 15 minutes. That helps with every
  device, as a change can also get lost, or meet storage that takes no writes.
- **The problem `config_waits` in the health report** says that the device
  drops changes now. If your own limit works, they don't come from your
  usual way: find out who else sends them, and take that right away. The
  right content then arrives within 10 minutes.
- **The empty map is always taken,** if the domain isn't empty already. So
  you can switch off at once what somebody else switched on.
- **Answers are limited too:** 20 messages at once, then one each 30 s. They come
  later, and none is lost.

**Limits** (RCN-17). The registration's `config` gives them: never send
a content larger than `domain_bytes` in deterministic CBOR (512 bytes in
the default build, 16 KiB in the forwarder's), never more domains than
`domains`, and no message larger than `max_packet`. The device drops a
message too large for it, and the cloud never hears of it. **Check the
size before you publish:** 20 to 32 messages too large, at QoS 1, can stop
everything after them ([cloud-interop.md](cloud-interop.md), section 2).

**Kept across a restart.** The device keeps every domain, its counts and
its report numbers (RCN-14), and applies them before it connects. Its
first report after a restart tells you what it has: send only what
differs. A device that has never been configured reports every domain
empty, with `n` and `e` at 0.

**Storage lost.** A device that lost its storage, or a domain's record,
which includes a record it found damaged at a start (each carries a
CRC), reports what it has left: a domain back at `n = 0` and `e = 0` with the
factory's content (the empty map for most) is as the factory made it.
So keep each device's factory record of every domain for as long as you
keep the device, even once you drop older records of your changes; then
such a domain is in step with you, and you send it what you want, as to
a new device. The PoC's cloud does both.

**Storage that takes no writes.** A device whose storage is full or
failing still connects, registers and takes maintenance, but sends no
report and ignores your changes, as it could keep neither. So a device
that is registered and connected, and whose full report hasn't come within
a minute or two, may have a storage fault: raise an alarm, read its log
(`recon.failed`, `storage`) if you can, and repair it with maintenance.
Once its storage works, its full report comes by itself, within an hour,
or at once after a restart.

**The client's domains:**
- `debug`: log levels by module
  ([debug.schema.json](../api/schemas/recon/domains/debug.schema.json)),
  at once. A level more detailed than the device's build kept logs what
  the build kept.
- `mqtt`: the keep-alive and the reconnect backoff
  ([mqtt.schema.json](../api/schemas/recon/domains/mqtt.schema.json)),
  from the next connection.
- `fwd`: the forwarder's rules
  ([fwd.schema.json](../api/schemas/recon/domains/fwd.schema.json)), with
  each rule as in [fwd-rules.schema.json](../api/schemas/fwd-rules.schema.json);
  section 6.

## 5. Monitoring, holding and shutting devices out

Any device with a valid IDevID can connect, known or not, and,
limited until you release it (section 2), register and report its
configuration. That keeps the device simple, and moves the burden
here. **The system isn't safe without this monitoring.** Watch for:

- **Unknown devices:** a serial number the device database doesn't
  expect, or one whose registration you refuse.
- **A serial mismatch** between a registration and its topic (section 3).
- **Clones:** two connections with one identity, which take the session
  from each other. With MQTT 5 each then waits the long delay. With
  MQTT 3.1.1 each waits it after the third connection closed within
  10 s (architecture, R-17), so a pair still connects about twelve
  times an hour. On AWS IoT Core, the lifecycle events show
  them as disconnects for `DUPLICATE_CLIENTID`.
- **Traffic before registration,** other than an old QoS 1 message from a
  device of release 0.7.0 or earlier (section 3), and publishes the limited policy refuses: a device
  that tries them is outdated, faulty, or not what it claims.
- **Rates and sizes** beyond what the device's role explains. Since release
  0.8.0 a device limits what its application publishes, by default to 10
  messages and 32 KB a second, and reports the problem `publish_limit`. That
  stops a fault, not an attacker, and not an older device: keep limits of your
  own, above the devices' (a device that forwards for others may have a much
  higher one).
- **Repeated refusals,** of registrations or of changes (`rejected`), and
  devices that reconnect again and again.
- **Drift and conflicts:** domains with local edits, and how long they
  stay unresolved.

**Three measures, weakest first:**

| Measure | Where | The device | For |
|---|---|---|---|
| **Hold** | The broker's limited policy (section 2), and the registration's answer `hold` (section 3) | Stays connected; registers, takes configuration and, if its application asks, maintenance; says how it is; can publish nothing else | A device not yet released; one that is out of date, or took a bad configuration; one you suspect but still want to inspect and reconfigure (a quarantine) |
| **Deauthorize** | The first component that meets its identity: a TLS terminator, or the server's authentication | Refused at each connection, less and less often: with the defaults, after about 10, 20, 40 and 80 minutes, then every 3 to 6 hours (CONN-9, CONN-10). Let in again, it connects at its next try, or at once after a power cycle | A device you won't serve now, but may want back: lost, stolen, cloned |
| **Revoke** | The CA's revocation list, or OCSP | The same as deauthorized, for good | A key known to be compromised, and nothing else (section 8) |

**A hold and a quarantine are the same** at the broker and on the
device; they differ in why, and in who may release them. Releasing a
device you suspect should take more than releasing one that was out
of date: an investigation, and the authority section 3 asks for.

**The gate is no access control.** A hold, the gate (REG-8) and what
the device drops before `stored` (REG-15) stop an honest device. A
compromised one ignores them. What a device may publish, and what
reaches it, is the broker's to enforce.

**Shut a device out automatically,** at the first component that meets
its identity, so that it reaches as little of the cloud as possible:
deactivate its certificate, or block its serial number. **Don't revoke
the certificate** unless its key is known to be compromised: an IDevID
lasts the device's life and the device can't replace it, so a revoked
device is lost for good, while one that is deauthorized can be let in
again when it is found (section 8). Revocation is also late: a broker
loads its revocation list at start or on a timer, and checks only new
connections.

**A changed authorization ends nothing by itself**
([cloud-interop.md](cloud-interop.md), question 11, G4). A broker
checks an identity when it connects, and some check a topic only when
a subscription is made. Know how yours applies a change to a
connection already up:

- **Mosquitto,** with the ACL in section 2: after SIGHUP, the change
  applies to every message from then on, and connections stay up, so
  holding or releasing needs no disconnection. It can't refuse one
  certificate's identity by itself: its dynamic security plugin, with
  `use_identity_as_username`, lets in a client it doesn't know, and
  one it has disabled (disabling only ends the connection). Deauthorize
  in front of it, at a TLS terminator, or with an authentication plugin
  of your own.
- **EMQX** checks a publish against its rules when it is made, so a
  changed rule, loaded again (its REST API, or `emqx ctl conf load`),
  applies to connections already up; a subscription it checks only
  when it is made. It may cache its decisions for a client a while:
  after a change, clear the client's cache (`emqx ctl authz
  cache-clean`), or kick the client, which with MQTT 5 is a DISCONNECT
  for an administrative action and with 3.1.1 a close. Deauthorize
  with its ban list, and kick the client if it is connected.
- **AWS IoT Core** caches policies: a change takes 6 to 8 minutes to
  apply, and its documentation doesn't say whether a connection already
  open is checked again
  ([AWS IoT Core policies](https://docs.aws.amazon.com/iot/latest/developerguide/iot-policies.html)).
  Release a device, wait that long, then answer `stored`. To hold or
  deauthorize one, end its connection with the `DeleteConnection` API
  as well.

**In batches.** A device whose connection the server ends, after it
had been up a minute, tries again within a second: a connection just
closed, as Mosquitto closes one, or a DISCONNECT for an administrative
action, as EMQX's kick sends. Hold, release or
deauthorize thousands at once, and they all come back together:
change them in batches, within the connections a second your broker
takes (AWS IoT Core sets a quota for each account).

Data from a device the database doesn't know, or doesn't know yet, should
be ignored by the back end, not trusted.

### Devices that ask whether you still hear them

A device with a system monitor ([maintenance-guide.md](maintenance-guide.md), section 5) asks twice a
day, and restarts itself if nothing answers it for days. The reference applications, with the
monitor on, publish `{"id":"5f3a90c1"}` on `d2c/{serial}/check`, and expect the same on
`c2d/{serial}/check/ack`. Your part:

- **Answer from the application that handles the devices' data,** not with a rule in the broker. An
  answer that comes while your back end is down hides the very fault.
- **Answer at once, with that ID, not retained,** and with nothing else: orders are maintenance (section 7).
- **Tell a person about a device whose check doesn't come** for a day and a half, before it
  acts by itself. Many at once are your fault or the network's, not the devices'.
- **Restore the answers before anything else after an outage.** Devices restart after three days of silence by default.
- **Count the restarts over the fleet.** After one, the registration's application section has
  `"monitor":{"restarts":2,"silent_s":777600}`: how many in a row, and the silence before them. A rise means
  that something is wrong, though each device came back.

### The health report

A device with the health module says how it is on `d2c/{serial}/health`, every hour and at
once with a problem: its connection, its work, its problems, and its modem
if it has one ([health-report.md](health-report.md),
[health.schema.json](../api/schemas/health.schema.json)). The module
is there since release 0.7.0. **Allow the topic before the first device sends one** (section 2). Refused, a held device's report is
lost, just when you need it. On a server that ends the connection after an
unauthorized publish (section 2), the device loses its connection with each
report. And if a connection ends within a minute of a refusal, for whatever
reason, the device waits its long delay before it comes back (CONN-9).

- **Store it, and answer nothing.** The device knows from the PUBACK that
  it arrived. Give monitoring access to this topic alone, not to the
  devices' data.
- **Alarm on few things first:** `app.done` that stands still while
  `app.expected` rises; anything in `problems`; and silence, a device that
  is connected but has sent nothing for two of its `interval_s` and a
  keep-alive. Collect the other numbers until you know what is normal.
- **A problem with `ended_s` is over.** It came and went between two reports.
  Several of the same code are a fault that comes and goes.
- **Set the interval for each device,** from 300 to 86400 s, with
  `{"interval_s": 900}` in the reconciled domain `health`
  ([health.schema.json](../api/schemas/recon/domains/health.schema.json)); `{}`
  gives the application's own back, an hour by default. A device has the
  domain only if its application gives it: look for it in its state report.
- **Take the difference of two reports.** The counters run from the
  device's start. After a restart, begin again from 0. A smaller `uptime_s`
  isn't the only sign: a device that restarted soon after a report may have
  run longer since. Without a restart, `uptime_s` grows by the time between the two
  reports, and after one it is at most that time. So take it as restarted
  if `uptime_s` is less than that time and half of the `uptime_s` before,
  added together: this leaves room for a slow network and an inexact clock.
- **What isn't there isn't 0.** The modem's levels come only when they are
  new, and a modem in much trouble may leave out its longest lists
  (`tech_s` first, then `pdp_causes` and `rejects`) for want of room. They
  count on, and come back in a later report.
- **Compare like with like:** by `link.type`, then by `tech` and `operator`,
  and by the software's version from the registration. Many devices with
  the same problem at once point at the network, a release or your own
  side, not at the devices.

The [demo cloud](https://github.com/mmikki/lean-iot-cloud-demo) does this
with the real client: it stores the reports, finds restarts and raises
alarms, and can break a device on purpose to show them
([its health.md](https://github.com/mmikki/lean-iot-cloud-demo/blob/main/docs/health.md)).
It is for demonstration only.
- **Don't refuse a report for a field you don't know.** A newer device may
  send more. Our schema describes one release and allows nothing else, so
  by itself it refuses such a report. Ignore its errors about names that it
  doesn't have: those of `additionalProperties` where that is `false`, and
  of `propertyNames` inside a part, such as a new reason in `client.ended`.
  Limit such names yourself, to 32 characters of `a-z`, `0-9` and `_`. Any
  other error refuses the report.
- **Don't believe it blindly.** The device may be broken, or not honest.
  Check it against the schema, as above, limit how much a device may send,
  and never let a report release a device.

## 6. The forwarder's traffic

A Linux device with the forwarding module also carries messages for
programs on the device ([forwarder-guide.md](forwarder-guide.md)):

- **Up:** `d2c/{serial}/fwd/...`, at the local publisher's QoS (QoS 2
  becomes 1). The payloads are the local programs', untouched.
- **Down:** the device subscribes to `c2d/{serial}/fwd/#` with QoS 1. A
  message there goes to the local broker by the rules, once the
  registration is answered `stored`: before that, and while held or
  refused, it is dropped (section 7). A held device's forwarder does
  nothing, and the limited policy (section 2) closes its topics; what a
  technician on site needs is the application's local interface.
- **Duplicates up.** A QoS 1 message may arrive twice, after a crash or a
  restart of the forwarder: up to its window, 16 by default. Make the
  handlers of forwarded topics tolerate a resend, for example by an ID in
  the payload.
- **Rate.** The forwarder keeps under the cloud profile's publish rate,
  100 a second on AWS IoT Core, or less if the integrator set its share.
  The application's own publishes share the same limit.
- **Rules from the cloud,** in the reconciled `fwd` domain, its content
  the rules in CBOR. A set is checked whole; a set the device refuses is
  `rejected` in its report, its log says what is wrong, and the old set
  stays in use. The rules can't reach outside the namespaces the
  integrator set on the device. A forwarder's build announces
  `domain_bytes` of 16 KiB, which fits 64 short rules but fewer with
  very long topics.

## 7. Messages to the device

**Configuration, a command or maintenance?** The three differ in what
they are for, not in how large a change they make:

| | Configuration | A command | Maintenance |
|---|---|---|---|
| **Says** | how the device shall be, from now on | do this now, as part of your work | do this to yourself, so that you are fit to work |
| **Examples** | the telemetry interval, a lamp that shall stay on | read a value now, open a valve, blink an LED | update the software, restart |
| **Lasts** | until changed: compared at each connection, and sent again if it differs (section 4) | once | once |
| **Topic** | `c2d/{serial}/cfg/...` | the application's, such as `c2d/{serial}/cmd` | `c2d/{serial}/maint` |
| **Reaches a held device** | yes | no | yes, if its application asks for it |
| **Reaches a refused device,** or one not yet answered | no: it waits for `stored` or `hold` (section 3) | no | no |
| **Who may send it** | whoever is responsible for the settings | the service, or its users | the fewest: those who may change the device's software |

**To tell a command from maintenance, ask: should a device you have
taken out of service still do this?** Holding a device means that you
don't trust it, for now, to do its work.

- **If not, it is a command.** Whatever acts on the world around the
  device is one, however small: a valve, a motor, a lamp. The hold must
  stop it.
- **If so, it is maintenance.** It works on the device itself, and is how
  a held device becomes fit to release.

So never put an action on the world on the maintenance topic to get it
past a hold: a safe state is for the application to take by itself when
it is held (section 3), not for a message to order. And don't send an
update as a command, or the devices that need it most, those you hold for
running the wrong software, never get it.

A held device can't answer maintenance: the limited policy (section 2)
lets it publish only its registration and its configuration. You see the
result in its next registration, by the software's version and the
restart's reason. The reference applications restart on
`{"op":"restart","id":"r-17"}`, and the next registration has
`"last_order":"r-17"` in the application's section. So give each order an ID
of its own, wait for the registration that names it, and tell a person if it
doesn't come in time. They restart for three such orders at once, and then for one an
hour. One too many is refused, and is the problem `orders_refused` in the health report.

Both reference applications also take an update,
`{"op":"update","id":"u-42","version":"1.3.0"}`: a version, never an address.
The registration then has what became of it:
`"update":{"id":"u-42","version":"1.3.0","result":"trial"}`, and once it is confirmed
`installed`. **Answer the registration on trial:** without your answer the
device takes its new software for cut off, and goes back. `went_back`, `refused` and
`failed` say that the old version runs. After `failed`, order again, with a new ID.
The device takes three such orders at once, and then one each 6 hours, whatever became of them.
After the others, find out why first. Update a few devices, wait
for `installed`, and only then the rest.

**The Linux device fetches its update over HTTPS. The firmware reads it over
MQTT,** by asking for one piece at a time:

```text
d2c/{serial}/fw/get               {"version":"1.3.0","place":"B","at":65536,"len":512}
c2d/{serial}/fw/1.3.0/B/65536     the bytes, and nothing else
```

**Your part is one function without a memory:** read that file, from `at`, at most `len`
bytes, and publish what you read at QoS 0, not retained, on the topic that
repeats the question. `answer()` in `tests/firmware/pieces.py` is all of it.

- **Send a short piece at the end of the file,** an empty one if the file ends just
  there. That is how the device knows. An empty one at `at` 0 says that there is no such file.
- **Don't push pieces, number them or send them again.** The device asks again for what it missed,
  and drops what it didn't ask for.
- **Take the serial number from the topic,** which the broker has checked, and the rest as input from
  a stranger: look the version and the place up in a list, never build a
  path from them, and limit `len`.
- **Each release has two files,** one for each place (`A` and `B`) in the device's flash.
- **Update a fleet in waves.** Each device may ask some 20 times a second, and all
  of them share your account's limit ([api-design.md](api-design.md), section 40.4, with
  what it costs in AWS).

**Maintenance is the last thing that may fail.** A device that can't be
updated or restarted from afar is lost. How to build the device's side, with
few dependencies, a small interface and a way back, is in
[maintenance-guide.md](maintenance-guide.md).

### After a reconnect

A device may reconnect to a server that has lost its session. That
happens when the server restarted without persistent sessions, or when
the device was away longer than its session expiry. The device then
subscribes again by itself. Until the server has those subscriptions
back, a message to the device is lost, even at QoS 1: MQTT delivers
only to a subscription the server has. The device's log says when they
are back (`mqtt.resubscribed`, with the time since its CONNACK), but the
cloud isn't told ([cloud-interop.md](cloud-interop.md), question 10).

So, for the application's own messages to the device, such as commands:

- **Expect a reply, and send again if none comes** within a timeout.
  Give each command an ID, so that the device can recognise one that
  arrives twice and do it only once. **Send it again unchanged, with the same ID,** as
  with a new one it is a second command, and never use an ID again for
  another command. The reply to a repeat is the first one's: it says what was done then.
- **Limit what each user and service can send,** in commands and orders, to one device
  and to all of them (for the configuration, see section 4). Raise an alarm when a
  device refuses some as too many: it is a fault or an attack. The reference
  applications say `"error":"too_often"`, but in a flood only once, and have the
  problems `commands_refused` and `orders_refused` in their health report. Don't send
  those again at once.
- **Send the next command when the reply to the last has come,** or two at a time. The reference
  applications have two replies under way at most, and on a slow link a third command is dropped
  without an answer, and counted in `commands_refused`. Send it again with the same ID.
- **Send state as configuration, not as a command** (section 4). The
  device reports its state on every connection, once its subscription
  is in place, and the cloud answers what differs. For state the device
  takes as it is, a retained message also works: the server sends it
  with the subscription, if that comes after the registration (below).
- **A connection isn't a sign that the device can receive.** A notice
  that it connected, such as the server's lifecycle event, comes before
  its subscriptions are back.
- **Forwarded traffic down** (section 6) is the same as commands.

How the device protects itself, against repeats and against too many, is in
[command-guide.md](command-guide.md), for whoever writes its application.

**Nothing reaches the application before `stored`** (REG-15). A device
with a kept session gets what the broker queued for it while it was
away right after its CONNACK, before it has even registered: old
commands among them, and retained messages at each subscription. Until
you answer the connection's registration `stored`, and while you hold
or refuse it, the device acknowledges each such message and drops it.
So:

- **Send commands after `stored`.** Keep a command for an absent device
  in the cloud, and send it once you have answered its registration;
  your reply timeout (above) resends one that crossed the answer.
- **Give each command an expiry:** with MQTT 5, the Message Expiry
  Interval, which the broker applies while the message is queued, so a
  command meant for yesterday's state doesn't act on today's. MQTT
  3.1.1 has none: there, send commands only after `stored`.
- **A retained message on the application's topics** reaches a device
  only if its application subscribes after it is registered, as the
  broker sends it with the subscription. For state, configuration
  (section 4) is the better way.
- **Maintenance while held.** An application may mark one subscription
  for maintenance: its messages pass once you have answered the
  connection's registration `hold`, never before an answer and never
  while refused. The reference application uses `c2d/{serial}/maint`.
  Keep it a topic of its own, so that the limited policy (section 2)
  can admit it beside `register` and the configuration's topics, and so
  that fewer
  people may publish there than may send commands. A maintenance
  command is as powerful as whoever sends it (section 8): give it an
  expiry, and check what software it names as any update.

Registration and configuration need none of this. The device subscribes,
and waits for the server's SUBACK, before it sends its registration or
its report, and the cloud only answers what it has received.

## 8. Nothing done remotely may be irreversible

**The rule: no remote operation may be irreversible, and none may end
remote access to the device for good.** Assume that one day someone
else will run the cloud's operations: an attacker with an operator's
stolen credentials, or with the back end itself. Well-financed attackers
have done exactly this, turning a vendor's own management channel
against its fleet and leaving devices unusable in their tens of
thousands until replaced by hand. Whatever the defences, a determined
attacker may get through them, so the damage they can do must be the
damage that can be undone.

So the cloud must not have, or build, capabilities such as:

- **Moving devices to another server** by MQTT 5's Server Reference.
  The device never follows one (CONN-11; cloud-interop.md, question 6):
  it reconnects to the host the integrator configured, and logs
  `mqtt.server_reference`. Give that host as the broker cluster's
  load-balanced name, so evacuating or rebalancing a node, as EMQX can,
  moves devices without one. Following a server's word on where to
  connect could hand the fleet to whoever runs, or takes over, a server;
  supporting it would need a security design of its own first.
- **Configuration that can cut the device off:** a server address,
  keep-alive or reconnect delay that keeps the device away, or rules
  that stop it from reporting. The client's own `mqtt` domain has
  limits for this reason; keep the application's domains to the same
  standard.
- **Revoking a device's identity** to shut it out, when deauthorizing
  it would do (section 5).
- **Releasing a device** with no more authority than a configuration
  change takes (sections 3 and 5): whoever could send a bad
  configuration could then also undo the hold that stops it.
- **Wiping or disabling a device,** or erasing what it needs to boot and
  connect.
- **Firmware without a way back:** an update the device can't roll back
  from when the new firmware fails to connect.

What the client does on its side: the `mqtt` domain's limits keep a
mistake, or an attacker, from making the device unreachable or flooding
it; a device refused by the broker or TLS tries again at least once a
day (CONN-9, CONN-10); a refused registration only stops it, never
sends it away (REG-6); and the device keeps the configuration and
firmware it was given until the cloud sends others. The registration's
hold (section 3) is the checkpoint to put a fleet right after a bad
configuration: nothing but configuration reaches a held device, and
maintenance if its application asks for it (section 7), so whoever may
send maintenance needs more authority than a command takes. And the `mqtt` domain falls back by itself (RCN-22;
[api-design.md](api-design.md), section 30), as its keep-alive can cut
a device off for good: your new `mqtt` content is on trial until a
connection with it has its registration answered, `stored` or `hold`.
After three attempts with it that got through TLS but whose CONNECT
wasn't accepted, such as CONNECTs a broker refuses for their keep-alive,
spread over at least half an hour, the device goes back to the content
before, or from content that had passed to its
initial content, and reports the change as taken back (section 4).
Network and TLS failures never count, so an outage or a TLS refusal
never resets a device's settings, nor does a connection accepted and
lost after; nor is the device's own content, the factory's or a
technician's, ever taken back. A broker can cause every ending that
counts: if many devices take a change back at once on one broker,
look at the broker before sending the change again, as one in an
attacker's hands could have refused them on purpose (`recon.fallback`
says what led to it). With the reconciled model
only: the simple model, kept for learning, has no fallback.

## 9. Testing the cloud against the device

- **iotc-ref,** the client's reference application, runs on Linux with a
  SoftHSM2 token and registers, takes configuration (with
  `--state-dir`), and with `--forwarder` forwards ([README](../README.md)).
- **The system tests** play the cloud's side: the registration handler
  in [`tests/system/conftest.py`](../tests/system/conftest.py)
  (`CloudHandler`), and the PoC's reconciling cloud on the broker in
  [`tests/system/recon_bridge.py`](../tests/system/recon_bridge.py), with
  Mosquitto and the ACL in section 2. Limited until released, a kick
  and a deauthorization are in
  [`tests/system/test_authorization.py`](../tests/system/test_authorization.py),
  on Mosquitto and on EMQX. Every message both ways is checked
  against its schema. They are a small reference for the back end.
- **The schemas** in [`api/schemas/`](../api/schemas/) are the contract.
  Validate what you send against them, and what you receive.
