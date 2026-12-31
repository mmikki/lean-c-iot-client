# Commands: a device that protects itself

A guide for the integrator who writes the code that obeys messages from the
cloud. What a command is, how it differs from configuration and maintenance, and what the
cloud must do, is in [cloud-guide.md](cloud-guide.md), section 7. Restarts and
updates have a guide of their own, [maintenance-guide.md](maintenance-guide.md).

> **The device protects itself.** A message can come twice, late, or a
> thousand times, from a sender that is impatient, faulty or hostile. What
> happens then is decided in the device.

The client can't do this for you. It hands a command over without reading it:
only the application knows what it means to do it twice.

## 1. Two protections, against two things

| | **Do each command once** (idempotency) | **Limit how often** |
|---|---|---|
| Against | The same command again. The reply was lost, so the cloud sent it again, as it should | Too many new commands: a fault in the back end, an impatient user, a stolen password |
| By | The command's ID | A count and a time, kept in the device |
| No help against | Somebody who means harm: they send a new ID each time | One command that is done twice |

**You need both.** An ID alone looks like protection, and stops no attacker.

## 2. What a device obeys

Everything the device reads is below `c2d/{serial}/`:

| Topic | Read by | The same one again | An old one | Many new ones | Writes to storage |
|---|---|---|---|---|---|
| `register/ack` | The client | Changes nothing (REG-7) | Ignored: it names another connection's request | Harmless: a new word opens or shuts the gate, in RAM | Only when a configuration passes its trial |
| `cfg/change` | The client, then your `apply` function | Answered, not applied again | Refused: it was made for another state | Dropped, and sent again by the cloud: 20 at once for each domain, then one each 10 minutes. The empty map, off, is always taken (CMD-4) | Each change, the whole domain |
| `cfg/fetch` | The client | Answered again | Answered with the current state | Answered later: 20 answers at once, then one each 30 s (CMD-4) | No |
| `cfg/state/ack`, `cfg/audit/ack` | The client | Changes nothing | Ignored | Harmless: each counts only for what the device sent | The audit's, once |
| `fwd/...` | The local broker's programs | Passed on again | Passed on | The forwarder's buffer is bounded, and drops what is over (FWD-17) | Not by the client |
| **`cmd`** | **Your application** | **Yours.** The reference applications send the same reply (CMD-2) | Yours, beside its expiry and the gate | **Yours.** The reference applications refuse them (CMD-3) | Yours. Theirs: no |
| **`maint`** | **Your application** | **Yours.** The reference applications ignore it, if it is one of the last four | Yours, beside its expiry and the gate | **Yours.** The reference applications refuse them (CMD-3) | The ID of each order done, and how many |
| `fw/...` | The reference firmware's update | Dropped: only the piece it waits for is taken | Dropped | Dropped: the device asks for each | The new software |
| `check/ack` | The reference applications' monitor | Ignored | Ignored: it names another question | Ignored | No |

The configuration's topics are the reconciled model's.

**For all of them, the client**

- drops your application's messages until the cloud has answered `stored`, and while the
  device is held or refused (the gate, REG-15). Only a subscription that you mark for maintenance
  passes a hold;
- keeps its memory bounded, and drops a message that is too large;
- gives you the message's properties, with MQTT 5: in `props`, if there are any, `expiry_s` is what
  was left of its expiry when it came.

**It doesn't tell you that a message is a repeat, and MQTT's DUP flag doesn't
either.** The cloud's second try is a new message, with DUP 0. And a message with
DUP 1 may be the first that reaches you.

**Before you add a message, fill in its row.** One that you can't fill in isn't ready.

## 3. Rules for your own commands

### 3.1 Ask for a state, not for a change

`{"do":"valve","id":"c-9","open":true}` can be done twice in a row without harm.
"Toggle", "one step more" and "5 ml more" can't. So prefer a state, and if it shall
last, make it configuration.

**That doesn't replace the ID.** The reply to "open" is lost, somebody sends
"close", and then the cloud sends the first "open" again: the valve is open, and
everybody thinks it closed.

**An action that mustn't last has its own end.** "Open for ten minutes": the device
closes the valve by itself, also when the connection is lost or
the device is held. Never rely on a second command to end the first.

### 3.2 Do each ID once

- **Refuse a command without an ID.**
- **Keep the last IDs, each with its reply.** When one comes again, send the same
  reply, and do nothing. The cloud repeats a command because it didn't get the reply. The
  reply says what was done then. What is so now, your telemetry says.
- **Keep only commands that change something.** A question, such as a ping, can be answered
  anew. If you kept it too, a flood of them would push out the IDs that you need.
- **Keep at least as many** as the cloud can have open at once. When there is
  no more room, the oldest goes.
- **The same ID with another content is a fault.** Refuse it, and do neither.
- **If the action takes long,** a repeat is answered with "under way".
- **A restart forgets what is in RAM.** If doing it twice would do harm, write
  the ID to storage before you act. A power cut in between then loses the command
  rather than repeating it. When that ID comes again, answer that you don't know whether it was done,
  and let a person decide.

### 3.3 Limit how often, by what it costs

| It costs | Such as | Limit it by |
|---|---|---|
| Wear, or danger | a motor, a relay, a valve, a dose | what the part is made for: starts an hour, a pause between two, an amount a day |
| Flash | whatever is stored | the writes a day that the flash can take for the product's whole life |
| Data and battery | a picture, a log, a scan | bytes a day |
| The device's work | a restart, a long measurement | few, and rarer each time ([maintenance-guide.md](maintenance-guide.md), section 3) |
| A reply | every command, a ping too | a few a second. Replies and telemetry share the client's publish limit (MQTT-12), so a flood of pings can crowd out your telemetry. And only so many may wait for their acknowledgement at once, see below |

- **The way to the safe state is always obeyed:** `off`, `close` or `stop`, whichever is safe on your
  machine. No limit, no full memory and no ID seen before may stand in its way. Otherwise somebody uses up
  the limit, and nobody can stop the motor. Doing it twice does no harm.
- **Each kind has its own limit.** With one for all, a flood of pings keeps out the command that matters.
- **Refuse at once, and say so,** such as with `"error":"too_often"`. Don't keep it for later: it
  would be done when nobody expects it.
- **But not each time.** A refusal is a reply, and costs as much as one. In a flood say it
  once, and count the others. The same goes for the log.
- **Count the replies that wait, too.** The client holds 4 QoS 1 messages of the application's until the server has
  acknowledged them (`IOTC_QOS1_SLOTS`). On a slow link a limit in time isn't enough: a few replies at once
  take all 4, and a reading is refused with `IOTC_E_FULL`. Let replies have half of them. What can't be
  answered isn't done, but for the way to the safe state, and the cloud sends it again.
- **No message lifts a limit.** It is fixed in the software. If it can be configured, the
  software has a highest value that no configuration gets past.
- **Keep the count in storage if a restart would be the way round it.** Whoever may
  send maintenance could restart the device between two commands.
- **Tell operations.** Give it as a problem in the health report (`iotc_health_problem()`).
  Many refusals are a fault or an attack.

### 3.4 Refuse what isn't right

- An unknown command, a missing value, or one outside what **this device** may do: check it against the
  machine, not only against the format.
- A retained command: it is for now, not for whoever subscribes later.
- A late one. Every command needs an expiry, which the broker applies while it waits. The device often has no clock
  that it can trust, so it can't judge the age itself.

### 3.5 A dangerous command stays dangerous

These rules slow an attacker down, and stop faults. They don't make a dangerous command safe: one may
be enough, at the wrong moment. So:

- **The device refuses what is unsafe in its present state,** whoever asks. What must
  never happen is prevented by hardware, not by a message that doesn't come.
- **For commands that can hurt somebody,** consider signing them, in two steps:
  [site-gateway.md](site-gateway.md), section 7. It is a design, and not built.

## 4. Prove it

- Send each command twice with the same ID: done once, and answered twice.
- Lose the reply, and let the cloud send it again.
- Send "open", then "close", then the first "open" again: it stays closed.
- Send the same ID with another content.
- Send it, cut the power at each step, and send it again.
- Send a thousand commands with a thousand IDs. Is the telemetry still sent? **Is `stop` still obeyed?**
- Do it on a slow link too: hold back the acknowledgements. Is every reading still taken?
- Do the same with orders to restart, and with changes of the configuration.
- Restart the device in the middle of it: does the limit hold?
- Hold the device, and cut its connection, while an action runs: does it end by itself?

## 5. An example

The reference applications follow these rules ([api-design.md](api-design.md), section 61):

| Rule | Where |
|---|---|
| Each command done once, a repeat answered the same, the safe state always obeyed, and at most 2 replies waiting (3.2, 3.3) | `app/ref_commands.h` |
| A limit for each kind, and what was refused in the log and the health report (3.3) | `app/ref_limit.h` |
| Orders to restart and to update, limited across restarts (3.3) | `app/ref_maint.h` |

**Change these when you copy them:**

- **The limits.** Theirs suit a simulated LED: 10 times at once, then once each 6 seconds.
- **The IDs of the commands are in RAM only.** After a restart, a repeat is done again. The LED is off then,
  so it does no harm. "5 ml more" would: store its ID first (3.2).

**Changes of the configuration have their limit in the client itself** (CMD-4), so your application does
nothing for them ([api-design.md](api-design.md), section 62). Your `apply` function may still be called 20
times in a row: it must bear that. **The simple configuration model has no such limit.** It is for learning only.
