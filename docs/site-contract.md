# A site gateway and the cloud: the contract

**Status:** a draft of 2026-12-30. The reference site in [lean-iot-cloud-demo](https://github.com/mmikki/lean-iot-cloud-demo) runs all of it but the store, and it may change until that is there too ([site-gateway.md](site-gateway.md), section 13). Section 10 says what was tried.

**For** whoever builds either side: the programs on a site's gateway, or the part of the cloud that talks to them, the *site service*. You have read [site-gateway.md](site-gateway.md), which says why a site has a gateway and how its parts work. This document says what the two sides send each other, and what each must do.

The messages are in [asyncapi-site.yaml](../api/asyncapi-site.yaml), and their schemas in [api/schemas/site/](../api/schemas/site/).

## 1. In short

- **The devices' own messages** pass unchanged, with the gateway's name in front. There is nothing new in them.
- **Readings** go in batches. The gateway keeps each until the cloud answers that its database has it. A reading may come twice, and has a number, so the cloud can keep it once.
- **It is thrifty or fast, as you ask.** Normally readings wait until a batch is worth sending. While the site is *live*, they reach the cloud within a second or so, also when an outage has left a backlog.
- **The pack list** says which devices belong to the site. It is a configuration domain on the gateway, `site`. A new device is limited until the cloud releases it.
- **The site's state** says what the cloud can't see: who isn't on the list, who never came, how full the store is, which list is in use.

**The client doesn't change for this.** The gateway needs a store and a site program, and the cloud needs a site service.

## 2. Topics

With the forwarder's local namespaces set to `d2c/` and `c2d/`:

| Message | At the gateway's local broker | In the cloud |
|---|---|---|
| A device's, up | `d2c/SN-0001/register` | `d2c/GW-0001/fwd/SN-0001/register` |
| A device's, down | `c2d/SN-0001/register/ack` | `c2d/GW-0001/fwd/SN-0001/register/ack` |
| Batch | `d2c/site/batch` | `d2c/GW-0001/fwd/site/batch` |
| Its answer | `c2d/site/batch/ack` | `c2d/GW-0001/fwd/site/batch/ack` |
| The site's state | `d2c/site/state` | `d2c/GW-0001/fwd/site/state` |

**No device may be called `site`.** The list's schema refuses that name, and a device that isn't on the list can say nothing.

### 2.1 The forwarder's rules

The cloud gives them, as to any forwarder. For a site whose devices use the reference application's topics:

```json
{ "rules": [
  { "name": "register", "dir": "up",   "from": "+/register",  "to": "{1}/register" },
  { "name": "config",   "dir": "up",   "from": "+/cfg/#",     "to": "{1}/cfg/{#}" },
  { "name": "health",   "dir": "up",   "from": "+/health",    "to": "{1}/health" },
  { "name": "reply",    "dir": "up",   "from": "+/reply",     "to": "{1}/reply" },
  { "name": "firmware", "dir": "up",   "from": "+/fw/get",    "to": "{1}/fw/get" },
  { "name": "check",    "dir": "up",   "from": "+/check",     "to": "{1}/check" },
  { "name": "batch",    "dir": "up",   "from": "site/batch",  "to": "site/batch" },
  { "name": "state",    "dir": "up",   "from": "site/state",  "to": "site/state" },
  { "name": "down",     "dir": "down", "from": "#",           "to": "{#}" }
] }
```

- **Readings aren't there:** `+/telemetry` and `+/event` are the store's (4.6).
- **Don't write `site/#`.** It overlaps with `+/cfg/#`, and the forwarder then refuses all the rules.

### 2.2 Who may do what at the local broker

| Who | May publish | May read |
|---|---|---|
| A **limited** device | `register`, `cfg/...`, `health`, `fw/get`, below `d2c/` and its own name | Its own `c2d/...` |
| A **released** device | Everything below `d2c/` and its own name | The same |
| A device that **isn't on the list** | Nothing | Nothing. But its subscriptions are granted (5.5) |
| The **forwarder** | `c2d/#` | The topics of its rules, no more. Then the broker doesn't send it the readings at all |
| The **store** | `d2c/site/batch` | The readings' topics, `c2d/site/batch/ack` |
| The **site program** | `d2c/site/state` | Nothing of the devices |
| A **program that reads another system,** such as the plant's control system | `d2c/GW-0001/plant/...`, below the gateway's own name | Nothing |

A limited device is what the [cloud guide](cloud-guide.md), section 2, means by it. The site program writes the first three rows from the pack list.

**What has no certificate speaks as the gateway.** A control system's values come from the gateway's own program, so they carry the gateway's name, and the cloud knows whose word it is. Never give them a device's name.

## 3. The form of the site's messages

- **Deterministic CBOR,** as the configuration's messages are (RCN-3). A payload can then be carried as bytes, and the same content always has the same bytes.
- **Each starts with `v`,** now 1. Who gets a version that it doesn't know ignores the message and reports it.
- **Who sent it is in the topic only.** The cloud's broker has checked that name, and nothing in a payload can replace it.

## 4. Readings

### 4.1 A reading's name

**Three things name a reading for ever:** the gateway (from the topic), the store, and a number. The cloud keeps each name once.

- **The number** rises by at least one with each reading, and is never given out again, whatever is restarted.
- **The store's name** is 8 random bytes, made when the store is made. Without it, a new disk would start again at 1, and the cloud would take a day's new readings for old ones and drop them silently.
- **A copy of a store must take a new name:** a disk restored from a backup, or an image put on a second gateway.

### 4.2 The batch

In CBOR's readable notation:

```text
{ "v": 1, "store": h'5b1fd20c9a7e4410', "id": 118,
  "readings": [
    [90211, "SN-0001/telemetry", 1798624800125, h'7b2274223a32312e357d'],
    [90212, "SN-0042/telemetry", 1798624800371, h'a1617419086a', "application/cbor"] ] }
```

A reading is an array: number, topic without `d2c/`, time, payload, and the content type if the device gave one.

- **The payload is the device's, byte for byte.** Its signature, if it has one, still holds.
- **The time is when the gateway got it,** in milliseconds, or `null` if the gateway's clock hadn't been set. A wrong time is worse than none. If the clock is set later, the store may work the time out, but only before it sends the reading for the first time.
- **The numbers needn't follow each other,** nor come in order. So new readings can pass old ones, and thinning out old readings leaves gaps.
- **It must fit the forwarder's largest message,** 16 KiB with its topic, and the cloud's.

### 4.3 The answer

```text
{ "v": 1, "store": h'5b1fd20c9a7e4410', "id": 119, "refused": [ { "seq": 90230, "why": "too_large" } ] }
```

**It means: everything in this batch is committed, but what is refused.** The store deletes the committed readings, and sets the refused ones aside, for somebody to look at.

| `why` | Meaning | The store |
|---|---|---|
| `topic` | Not a reading: a store may not carry a registration, configuration or health | Sets it aside |
| `too_large` | Over what the cloud takes for one reading | Sets it aside |
| `conflict` | The cloud has another reading with this name: the store is a copy | Makes itself a new name, and sends all that waits again under it. A few readings may then count twice |

**The cloud refuses only what it will never take.** A device that the cloud doesn't know at this site is no such reason, as a technician may have added it an hour ago. The cloud then stores its readings apart, raises an alarm, and answers as usual. A person or a rule decides later whether they count.

### 4.4 What the store does

| | |
|---|---|
| **When** | When a batch is full, or its first reading has waited as long as it may (4.6) |
| **In flight** | 4 batches at most, of the forwarder's window of 16. The rest is the devices' |
| **What first** | New readings (4.7) |
| **No answer** | Sends the same bytes again after 30 s, then after twice as long each time, up to 15 minutes, with some chance in each wait, so that a thousand sites don't come back in step |
| **Expiry** | Each copy has a message expiry: the time until the next copy. So one copy waits during an outage, and not many |
| **Unanswered 5 times,** while other batches are answered | Splits the batch in two. A single reading that ends like this is set aside. Otherwise one reading that breaks the cloud's program stops the site |
| **The device's own expiry** | Drops a reading whose message expiry has passed, and counts it |
| **An answer for another store** | Ignores it |

### 4.5 What the cloud does

1. **Takes the gateway from the topic,** and checks that it is a gateway of a site.
2. **Checks each reading's device** against the site's list **at the reading's time,** not today's. The gateway's own name is always right. A device that moved to another site yesterday has readings here from the day before. For a reading without a time, today's list counts.
3. **Stores the readings it doesn't have,** in one transaction. For one that it has, it compares the content: if it differs, that is a `conflict`.
4. **Commits, and then answers.** It answers a batch that it has already in the same way.
5. **Doesn't answer when it can't store.** The gateway keeps the readings, and slows down by itself. The cloud needs no message that says "later".

**How long must the cloud remember the names?** As long as it keeps the readings: a copy may come after months, when a gateway comes back from a shelf. If the readings are deleted sooner, keep for each store the ranges of numbers that have come. They are few, as most numbers follow each other.

### 4.6 How long a reading may wait

The cloud decides it for each topic, in the domain `readings` ([its schema](../api/schemas/recon/domains/readings.schema.json)):

```text
{ "topics": { "+/telemetry": { "wait_ms": 600000, "live_ms": 250 },
              "+/event":     { "wait_ms": 250 } },
  "live_until": 1798632000 }
```

- **`wait_ms` is the normal wait.** Ten minutes makes full batches, and few messages.
- **`live_ms` is the wait while the site is live.** 250 ms still puts many devices' readings in one message.
- **`live_until` turns it on, and it ends by itself.** Somebody who forgets it pays for an hour, not for a year.
- **Name the topics one by one.** A filter such as `+/#` would also take `site/batch`: the store would store its own batches, without end. So the gateway refuses the whole content if a filter can match `site/batch`, `site/state`, or a device's `register`, `cfg/...` or `health`, or if two filters can match one topic.
- **An alarm has a short wait always.** It has nothing to do with live.
- **Live makes the way fast, not the devices.** How often a device measures and sends is its own setting, in its own configuration. The cloud changes both.

### 4.7 New readings first

**Without this rule, live doesn't work after an outage.** In our test a new reading waited behind 20,000 old ones, and none arrived in 20 s. The store keeps three queues, and always takes from the first one that has something to send:

| Queue | What is in it |
|---|---|
| **1. New** | Readings whose wait isn't over by more than 2 s |
| **2. Just missed** | Readings of the last hour that fell out of the first queue, in a short cut or on a full link. Oldest first, so that the gap in the operator's picture closes soon |
| **3. History** | All that is older, such as from an outage of a day. Oldest first |

**The link must not fill either.** Otherwise a new reading waits in the modem behind old ones that have already left. Nobody can tell the store how fast the link is today, so it finds out:

- **It limits the bytes in flight:** 14,000 at the start, never under 4,000, never over 56,000, which is 4 full batches. Queues 2 and 3 use half of that at most.
- **An answer within a second:** 1,000 bytes more. **A slower one:** half as many. On a link whose best answer takes over half a second, twice that best time counts in place of the second.

**What it doesn't do is make room.** If the devices send more than the link carries, the newest still go first, and the rest falls behind until it is quieter.

## 5. The pack list

### 5.1 The content

The domain `site`, on each gateway ([its schema](../api/schemas/recon/domains/site.schema.json)):

```text
{ "site": "site-12",
  "gateways": { "GW-0001": {}, "GW-0002": {} },
  "devices":  { "SN-0001": { "released": true },
                "SN-0002": { "released": true },
                "SN-0042": {} } }
```

| A device that is | In the list | At the local broker |
|---|---|---|
| New, or held | `{}` | Limited |
| Released | `{ "released": true }` | All its own topics |
| Shut out, another site's, or not known yet | Not there | It can say nothing and hear nothing. When it is taken off the list, its connection ends |

- **Limited is what you get by saying nothing,** as in the cloud. A technician adds a device as `{}`. Only the cloud releases it.
- **A gateway refuses a list without its own name.** So a list sent to the wrong site does nothing.
- **Both gateways of a site get the same list,** and so the same hash. The cloud sees at once whether they agree.
- **It lists each side by its serial number.** Which gateways a *device* accepts is a setting in the device (TLS-12), and no part of this.

**How many fit** in the 16 KiB that a forwarder's build takes: 680 released devices with serial numbers of 12 characters, or 510 with 20. A larger site needs a larger build, or two gateways with a list each.

### 5.2 When it changes

Everything that holds for a domain holds here: the counts, the refusal of a change that met a local edit, the report ([config-reconciliation.md](config-reconciliation.md)). In addition:

- **To release a device: first the list, then the registration's answer.** The cloud waits until the site's state (section 6) names the new list, and then answers `stored`. The other way round, the device sends its first readings to a broker that still refuses them.
- **To hold or shut out: the site service at once, then the list.** The service stops the device's messages itself, whatever the gateway does.
- **Don't change the list for each registration that waits for its configuration.** That hold lasts seconds, and the device keeps to it by itself. The list is for what an operator decides.
- **Release many devices in one change.** Each change carries the whole list, 2.5 KB for 100 devices.

### 5.3 A technician's edit

A local edit with a licence for the domain `site`. It is a whole new list, with one device more or one less. The cloud sees it as drift, fetches the content, and compares it with what it expected:

| The edit | The cloud |
|---|---|
| Added a device that was delivered to this site, or as a spare | Adopts it, and releases the device when it has registered |
| Added a device that it doesn't know, or that belongs elsewhere | Alarm. Takes it back, or a person decides |
| Released a device, changed the gateways or the site's name | Alarm, and takes it back: a technician may not |
| Removed a device | Adopts it, and asks why |

**If both changed the list while the link was down,** the gateway refuses the cloud's change. The cloud then sends a new list with both changes in it. **A device that the cloud has shut out stays out,** whatever the technician did.

**A new device needs the cloud once.** Its own gate opens only when the cloud has answered its registration. So during an outage a technician can connect a replacement, but it sends no readings until the link is back.

### 5.4 When the gateway has no list

| It has | It does |
|---|---|
| The empty map, and never had a list | Lets no device say anything |
| The empty map, but had a list before | **Goes on with the last one,** and names it in its state. Its storage was damaged or reset, and the cloud sends the list again as soon as it is there |
| A list without devices | The same. This is how the cloud empties a site on purpose |

The client starts a damaged domain again from the empty map ([config-reconciliation.md](config-reconciliation.md), section 2.5). So the last list must also be kept outside the client, or a damaged record stops a site that is offline. `iotc-ref` does it: it leaves the list in a file, and an empty map doesn't touch that file. The same holds for `readings`.

### 5.5 A device that isn't on the list

**Let it connect, grant its subscriptions, and deliver nothing.** Then it works within 5 minutes of its approval, by itself. It is connected already, and sends its registration again and again until somebody answers, with 5 minutes at most between two.

The two stricter ways look safer, but the client takes each for a refusal and waits (CONN-9, CONN-10). A technician who has just approved the device would stand beside it and see nothing happen:

| At the door | After the approval, with the client's defaults |
|---|---|
| Its subscription is refused | It doesn't register until 10 minutes after the refusal, not even on a new connection |
| Its connection is refused | The wait doubles each time, from 10 minutes to 6 hours |

**Nothing is lost by it.** Such a device has a genuine certificate, and what it sends reaches nobody. Limit how many may be connected, as for all devices.

**With Mosquitto 2.0** and its dynamic security plugin this takes a second file of rules, `acl_file`, with the one line `pattern deny #`. Mosquitto asks that file about messages only, and grants every subscription.

## 6. The site's state

Every 15 minutes, every 10 s while the site is live, and at once when something in it changes that matters ([asyncapi-site.yaml](../api/asyncapi-site.yaml) says what):

```text
{ "v": 1, "at": 1798624800000, "active": true, "list": h'd4c939d9…', "readings": h'8a3f0c55…', "live": true,
  "devices": { "connected": 36,
               "refused": [ { "serial": "SN-0042", "since_s": 4100, "last_s": 12 } ],
               "away": [ { "serial": "SN-0017" }, { "serial": "SN-0008", "last_s": 7400 } ],
               "denied": { "count": 3, "last": [ "SN-0023" ] } },
  "store": { "store": h'5b1fd20c9a7e4410', "waiting": 51840, "oldest_s": 5184, "delay_ms": 640,
             "used_pct": 3, "dropped": { "full": 0, "expired": 0, "too_large": 0 }, "set_aside": 1 } }
```

| Field | What the cloud does with it |
|---|---|
| `active` | Knows which gateway has the site. Two that say so for longer than a minute is an alarm |
| `list`, `readings` | Compares them with what it sent. Different for longer than a minute: the gateway has them, but doesn't use them |
| `live`, `delay_ms` | Knows whether live is really live. The cloud also sees it by itself: the time now, less the reading's |
| `refused` | Shows the devices at the door, so that somebody can approve them. At most 32: anybody with a genuine device could fill it |
| `away` | Shows the listed devices that aren't there. One without `last_s` never came: it wasn't installed, or it can't reach the gateway. At most 32, those first |
| `denied` | Alarms when `count` rises. A listed device sent what it may not: it is faulty, or somebody else's now. `last` names up to 8 |
| `store` | Alarms on `oldest_s`, `used_pct`, any `set_aside`, and any `dropped` that rises |

- **Send it until somebody has taken it.** Just after a restart of the local broker, the forwarder may not be back yet, and the message is lost without an error. Mosquitto tells the sender in its PUBACK: reason code 16, no matching subscribers. Then send the state again a second or a few later, as it is by then. Otherwise the cloud waits up to 15 minutes for it, and with it each device that it is about to release (5.2).
- **Leave `denied` out if you can't count.** Mosquitto 2.0 names a refused message only in its log, at the level `debug`, and not in the topics below `$SYS`. The cloud must not read a missing `denied` as none.
- **Two devices with one identity** have no field. The cloud sees them by itself: each time one pushes the other out, that one connects and registers again, without end.
- **No state for 40 minutes is an alarm** while the gateway is connected: the site program stands still.
- **It isn't the gateway's health report.** That one comes from the client in the gateway, and says how the gateway itself is. This one comes from another program and says how the site is. Either may stop while the other goes on.
- **It is a report, not a proof** ([site-gateway.md](site-gateway.md), section 9.4).

## 7. If one side is older, or missing

| | What happens |
|---|---|
| **The cloud has no site service** | Nothing is answered. The devices stay unregistered, and the store keeps everything. Safe, but it looks like a fault |
| **The gateway isn't released** in the cloud | Its forwarder carries nothing, so the whole site waits |
| **The site has no store** | A rule for the readings takes its place. They then go one by one, at once, but only about 50 a second at a round trip of 300 ms. In an outage they wait in the local broker, and are lost when its queue is full. The cloud sees only when they arrived, not when the gateway got them |
| **A later version of a message** | New versions come to the cloud first, then to the gateways. A store whose batches aren't understood keeps them |

## 8. What was decided, and why

| Decision | Instead of | Because |
|---|---|---|
| Payloads as bytes in CBOR | JSON with base64 | Base64 makes each payload a third larger. And it is one format with the configuration |
| Each reading has its number and its topic | A table of topics, or numbers counted from the first | It costs about 35 bytes for a reading, and thinning out and alarms first stay possible |
| Live is batches with a short wait | A second way for live readings | One way to build, test and secure. And above 50 readings a second it is the faster one |
| Live ends by itself | A switch | A forgotten switch costs money every day |
| An answer for a batch, with exceptions | An answer for each reading | One small message for 58 readings |
| Unknown devices' readings are kept apart | Refused | A refusal can't be undone when the technician was right |
| `{}` means limited | Listed means released | A mistake then locks out, and doesn't let in |
| One list for the cloud and the technician | A second one for the technician's additions | The configuration model already says who changed what, and what to do about it |
| A device that isn't on the list may connect | Refused at the door | It works minutes after its approval, not hours (5.5) |
| A message of its own for the site's state | A section in the health report | Two programs, and the health report's 1,200 bytes |

**Left out on purpose:** recordings, such as a minute of raw vibration, which are files and need another way; compression, which can come with version 2; signed commands, which need nothing from this contract, as they are the devices' own messages; the copy between two stores; the licence's format, which is the integrator's.

## 9. An example: a wind power plant

**A made-up plant,** to show how the parts fit. One large Linux device is the gateway. Forty FreeRTOS devices measure vibration, sound and temperature. The plant's control system has values of its own.

### 9.1 Every day: is it in good shape?

- **Each device sends a reading of 200 bytes every 10 s,** and the cloud lets it wait 10 minutes. That is about 6,000 messages a day instead of 346,000, and 83 MB. Nobody misses anything: a bearing wears out over weeks.
- **The devices send results, not raw signals.** One vibration sensor with 25,600 samples a second makes 51 KB a second. The device works out the level, the peaks and a spectrum, which fit in a reading.
- **The cloud decides from the trend,** and orders a service that isn't urgent. If the link is away for a day, the order comes a day later.
- **A strong vibration is an event,** with a short wait at all times. What must stop the turbine, the turbine's own protection does, on site.
- **The control system's values** are read by a program on the gateway, as `d2c/GW-0001/plant/...`. It should only read. A way for the cloud to control the plant is another decision, and needs signed commands ([site-gateway.md](site-gateway.md), section 7).

### 9.2 The start after a large service

The monitoring centre follows it in real time. The same devices, the same messages and the same store:

1. **Before:** the cloud sets `live_until` for the site, and each device's interval to 1 s. That is 40 readings a second: about 80 kbit/s, or 35 MB an hour.
2. **Ready?** The site's state says `live`, with the right list. Each device that should be there has a reading younger than 3 s. A backlog is no reason to wait.
3. **During:** each value on the screen shows its age. **After 3 s it is marked as old,** and never shown as if it were the present. A line that stands still looks like a calm bearing.
4. **If the link is cut,** all values turn old. People on site and in the centre have agreed before what happens then, such as stopping the start at the next safe step.
5. **After:** live ends by itself. The readings from a cut have closed the gap, so the record of the start is complete.

**The centre watches, the plant protects.** The view helps people to decide whether to go on. It isn't a safety function, and no limit that protects people or the machine may depend on it.

**Tried,** with 40 simulated devices, a round trip of 300 ms, and 20,000 old readings waiting as after an outage. Each screen value is as old as the wait on the way and the second between two readings:

| Link, up | 99% of the readings within | The oldest value on the screen | After a cut of 8 s, all values are fresh in | The gap is closed in |
|---|---|---|---|---|
| 1 Mbit/s | 0.5 s | 1.5 s | 0.6 s | 4 s |
| 300 kbit/s | 1.1 s | 2.1 s | 1.0 s | 5 s |
| 150 kbit/s | 1.2 s | 2.2 s | 1.1 s | 13 s |

A real cut takes a few seconds longer: TCP waits before it tries again, and if the connection has ended, the client makes a new one.

## 10. What was tried

On 2026-12-30, with `iotc-ref` and its forwarder from the main branch, Mosquitto on both sides, and Python in place of the devices, the store and the cloud:

| Tried | Result |
|---|---|
| The rules of 2.1, both ways | Accepted. With `site/#` in place of the two: refused, as overlapping |
| The forwarder's rights of 2.2 | 20 readings at the local broker, and the forwarder got none of them |
| A batch of 58 readings of 200 bytes, and its answer | 13,467 bytes, unchanged at the other end. Both pass their schemas |
| 4 batches, each sent 4 times while the link was cut | With the expiry, 4 messages came. Without it, all 16 |
| Section 9.2's start | Its table. No reading was missing at the end |
| Readings one by one, 100 a second, 300 ms | Fell behind: 21% within 3 s. In batches every 0.25 s: all of them, 99% within 0.5 s |
| 500 readings a second in batches, on 2 Mbit/s, with a backlog | 99% within 0.4 s |
| Two and a half times what a start needs, 100 a second, on 150 kbit/s, more than the link carries | The oldest value on the screen: 3.3 s in the middle, 5 s at most. Without the rules of 4.7 it was 6 s after 20 s, and rising |
| Both domains with `iotc-ref --site-dir`, in the system tests | A list of 680 devices arrives whole, 16 KiB. Another site's list and a filter `+/#` are refused, and the last files stay, also when the kept domains are lost |
| The size of a reading in a batch | Section 8's figure. Calculated |

**Then the reference site was built** in lean-iot-cloud-demo, without the store: the real firmware, `iotc-ref`, Mosquitto 2.0.21 with its dynamic security plugin, a site program, and the site service in the cloud.

| Tried | Result |
|---|---|
| A device that isn't on the list, its subscription refused | It didn't register for ten minutes, also once it was on the list, and on a new connection too |
| The same, its subscription granted (5.5) | It hears nothing. Once it is on the list, its next registration passes |
| A device taken off the list | Its connection ends at once. The others' go on |
| `stored` after the list (5.2), with the site program stopped | The device stays held until the program is back |
| No list any more, and the local broker restarted (5.4) | The site goes on with its last list |
| The site's state, sent just after a restart of the local broker | Lost, with reason code 16. Sent again, it arrives |
| Readings without a store, one a second, the link cut for 75 s | None of 106 was lost. The 74 from the cut came within a second after it, all with that time |

**Not tried:** a real mobile network, with its losses and its changes of cell; the time that the cloud's database and web page need; a real store, so the domain `readings` and all of section 4 with one; `away` and `denied`, which the reference site doesn't send yet; and anything of section 5.3.

**For a site's programs,** `iotc-ref --site-dir DIR` takes both domains from the cloud, checks them, and leaves each in a file, `site.cbor` and `readings.cbor`, exactly as the cloud sent it. The hash of a file is then the one that the site's state names.
