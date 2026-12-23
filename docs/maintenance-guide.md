# Updating and restarting a device safely

A guide for the integrator who builds a product on the client. What
maintenance is, and how it differs from a command, is in
[cloud-guide.md](cloud-guide.md), section 7. This guide is about the
device's side: how to build it so that it still works when little else does.

## 1. Why it is the most critical thing the device does

**A device that can't be updated or restarted from afar is lost.** Someone
must travel to it, or it is thrown away. Any other fault can be put right
later, as long as this path works. So:

> **The path that repairs the device must depend on less than what it
> repairs.**

It is also the most powerful path: whoever controls the software controls
the device. It must be the hardest to break and the hardest to misuse.

## 2. Few dependencies

List everything that must work for an update to succeed. Each item is a way
to be locked out.

**An anti-pattern:** a Linux device receives its update order through a
local Mosquitto, which passes it on to an update service. Now the broker, its
configuration, its storage and its start order must all be healthy before
the system that holds them can be repaired. If the update is for a fault in
Mosquitto, it can never arrive.

| Instead of | Do this |
|---|---|
| Routing maintenance through a local broker, or through the forwarder | Subscribe to `c2d/{serial}/maint` in the process that holds the cloud connection, and start the updater directly |
| An updater that needs the product's own services, database or containers | A small program that needs only the operating system, the network and the flash |
| Writing the update where the product keeps its data | Space reserved for it, so that a full disk can't stop it |
| Configuration that must be right before an update can run | An updater that works with built-in values |
| A program that exits when it can't write its state | One that starts with what it has, connects, and says that its storage fails |

The forwarder doesn't help here in any case: its traffic is stopped while a
device is held (REG-15), which is when maintenance matters most.

## 3. A small interface

Two operations are enough: **update** to a named version, and **restart**.
Every other one is more to secure, test and keep working.

- **The message says which, the device decides whether.** It names a
  version. The device takes the software only from where it was built to look, and
  only if the maker's signature on it is valid.
- **Never a script or a shell command** in the message: that gives the whole
  device to whoever can publish one.
- **Do each order once.** Give it an ID, and keep the last one done in
  storage. With QoS 1 the same message can come again.
- **Refuse what isn't understood,** and log it.

## 4. A restart that works on a device in a very bad state

**A message can't restart a device that no longer reads messages.** So a
restart needs layers, each needing less than the one before:

| Layer | Works when | Needs |
|---|---|---|
| The maintenance message | the client runs and is connected | the network, the client |
| A system monitor that checks with the cloud (section 5) | all seems well on the device, but the cloud has lost it | the operating system, storage for its counts |
| A software watchdog | a task or a process hangs | the operating system |
| A hardware watchdog | the operating system hangs | the chip |
| Power cut from outside, such as by a switched supply or the modem | nothing on the device works | nothing on the device |

- **Feed the watchdog only when real work is done,** such as from the
  client's loop after a step (EVT-8), never from a timer that keeps running
  while everything else hangs.
- **Stop politely, but only for so long.** Give the shutdown a few seconds,
  then restart anyway. A stuck service must not prevent the restart meant to
  cure it.
- **Leave the message handler first.** The client acknowledges a QoS 1 message when the
  handler returns. A device that restarts inside it never acknowledges, so
  the broker can send the order again after each start: a restart loop. With
  registration the client drops what the broker had queued (REG-15); keep the ID
  (section 3) all the same.
- **Being offline isn't by itself a reason to restart.** An outage would
  restart the whole fleet again and again. Without a system monitor, leave a
  device that can't connect to the client, which keeps trying. With one, a
  restart is its last step, and a limited one (section 5).

## 5. Staying reachable for years: a system monitor

A watchdog sees that the device runs. It doesn't see that the cloud has lost
it. A device can run for years with every watchdog fed, while a fault in its
modem, its routing or its own software keeps it from the cloud. Then no
maintenance message reaches it either.

A critical device can close that gap with a third layer, each backing up the
one after it:

```mermaid
flowchart LR
    HW["1. Hardware watchdog<br/>Does the operating system run?"]
    SW["2. Software watchdog<br/>Do the programs run?"]
    Mon["3. System monitor<br/>Does the cloud answer?"]
    Cloud["Its counterpart<br/>in the cloud"]
    HW -->|backs up| SW -->|backs up| Mon
    Mon <-->|"a check, once or twice a day"| Cloud
```

The monitor asks the cloud once or twice a day whether it still hears the
device, and expects an answer to that very question. MQTT's keep-alive can't
replace this: it shows that the broker is there, not that your back end
takes the device's messages and that its answers arrive.

### When it is worth it

| Worth it | Rather not |
|---|---|
| The device is critical, and a visit is costly or slow | A visit is easy, or losing one device matters little |
| Its connection is meant to be up always | It sleeps, or is often out of coverage |
| Its power is stable, such as with a battery behind it | A restart may drain it, or it may not start again |
| It runs for months or years without a restart | It restarts often anyway |

### The catch: a cure worse than the fault

**Silence doesn't say whose fault it is.** The cloud's handler may be down,
the network may be out, or the device may be broken. Only the last is cured by a
restart. A monitor that restarts too readily turns a short fault in the
cloud into restarts of every device, and takes away the stability it was
built for. So:

1. **Restarting the device is the last step.** Try what costs least first,
   and give each step time to work:

   | Without an answer for | Do |
   |---|---|
   | one check | ask again, within the hour |
   | a day | close the connection and connect again |
   | two days | restart the program that holds the connection, and the modem or network |
   | three days | restart the device |

   The times are an example for one or two checks a day. Set yours by how
   long your cloud could be out at worst: the restart must come well after.
2. **Limit the restarts, and make them rarer.** After one that didn't help,
   wait twice as long before the next, up to a week or more. Keep the count in
   storage: if a restart clears it, there is no limit. Only an answered check
   clears it.
3. **Spread them.** Add a random part of several hours, or the fleet restarts and
   connects at the same moment.
4. **A refusal is an answer.** A device that is held, refused or shut out is
   reachable: the cloud has decided. It must never restart for that. A
   restart would also make the refused device ask more often, as its delay
   starts again (CONN-10).
5. **Restart only when it is safe:** the outputs in their safe state, and
   enough power to start again (section 7).
6. **The answer is only an answer.** It says "heard", with the question's ID.
   If the cloud wants an update or a restart, it sends maintenance, with
   maintenance's authority. Otherwise the check is a second and weaker way
   to control the device.

Assume an attacker can block the answers: whoever controls the network can.
The limits in step 2 are then the most they can do: in the long run one
restart a week or so, not a device kept from its work.

### How to build it

- **Send the check over the connection the device really uses,** through the
  client. A connection of its own would test something else, and two
  connections with one identity push each other out.
- **Let something else judge it:** a small program, or on FreeRTOS a task,
  that needs only the time of the last answer. It still works when the
  client hangs. The software watchdog watches the monitor itself.
- **A registration's answer counts as well:** `stored` or `hold` comes from
  your back end. The monitor matters for the connection that then stays up
  for months. A held device may publish only its registration and its
  configuration (cloud-guide.md, section 2), so while held it doesn't send
  checks or count silence.
- **Measure time with a clock that only runs forward,** not the date, which can jump.
- **In the cloud, the same check works the other way:** a device whose check
  doesn't come is reported to a person, before the device acts by itself.
  Run the answering part as reliably as the broker, and tell many silent
  devices, a fault in the cloud, from one.
- **Say why.** The registration's restart reason is `reset`; say in the
  application's own section that it was the monitor, and how many times in
  a row, so that a fleet that restarts is noticed.

## 6. An update that can fail at any point

1. **Write beside the running software,** never over it: two places, of
   which one is in use.
2. **Check the signature and that it is for this model,** before it is
   ever started. Refuse a version older than the oldest you still allow,
   so that an attacker can't bring back an old fault.
3. **Switch in one step.** A power cut leaves the old software or the new,
   never a mixture.
4. **Run the new one on trial.** It is kept only once it has shown that **it
   can be updated again:** it has connected, its registration is
   answered, `stored` or `hold`, and its maintenance subscription is in
   place.
5. **Otherwise go back by itself,** through the watchdog or after a few
   failed starts, without waiting for the cloud.

Step 4 is the one most often missed. Software that starts and does its work
but has lost its way to the cloud looks healthy, and is locked out.

Keep the way back open for what surrounds the software too: new trust
anchors overlap the old ones (TLS-7), and stored data stays readable by the
version before.

## 7. Safety and authority

- **Restarting is an action on the world** if the device controls something.
  The application brings its outputs to a safe state first. If a moment is
  dangerous it may postpone, but only for a limited time, and it says so.
- **The safe state must hold without software:** during a restart, nothing
  is in control. That is for the hardware's design.
- **The fewest people may send maintenance,** and it takes more than sending a
  command (cloud-guide.md, sections 7 and 8). The signing key is kept apart
  from the cloud: then someone who takes over the cloud still can't install
  software of their own.
- **A few devices first,** then more. Stop by itself if they don't come back.
- **An expiry on each order,** so that a device back after a month doesn't
  carry out an old one.

## 8. What the client gives, and what you build

| The client | You |
|---|---|
| Delivers maintenance to a held device, if its subscription is marked `while_held`, and drops it before the registration is answered and while refused (REG-15) | What each order does |
| Starts, connects and takes maintenance when storage takes no writes, and says so (RCN-14) | An application that does the same with its own state |
| Keeps its memory bounded, whatever a server sends | Memory, flash and time reserved for the update |
| Always tries again, at least once a day (CONN-9, CONN-10), and takes back `mqtt` settings that cut it off (RCN-22) | The same care with your own settings |
| Reports the version and the reason for the last restart in the registration, from what the platform layer gives it | Watchdogs, the system monitor if you need one, the two places, the signature check and the way back |

## 9. Prove it

An update path that is tested only when all is well isn't tested. At least:

- cut the power at every step of an update;
- fill the storage, stop every other service, and then update;
- hang the application, and then the operating system: does it come back?
- offer a damaged, a wrongly signed, a too old and a wrong model's software;
- offer signed software that works but can't connect: does the device go
  back by itself?
- update and restart while the device is held;
- send the same order twice, and an expired one;
- with a system monitor: stop only the cloud's answers for a simulated month,
  and count the restarts. Then hold and refuse the device: it never restarts for
  that. And break only the device's side: it comes back.

## 10. The reference applications: one part of three

**The restart is an example to copy,** on Linux and FreeRTOS:

| What this guide asks | Where |
|---|---|
| An order done once, by its ID (section 3) | `app/ref_maint.h` |
| The handler left first, the outputs safe, a stop with a time limit (sections 4 and 7) | the main loops of `app/iotc_ref.c` and `app/freertos/iotc_ref_fw.c` |
| Watchdogs, fed only by real work (section 4) | `app/linux/ref_notify.h` and `iotc-ref.service`; `boards/mps2-an386/board.h` |
| The reason, and the order, in the next registration | the same; [api-design.md](api-design.md), section 35 |

On Linux, the program that faces the network has no right to reboot: it ends
with exit code 3, and its systemd unit reboots the system. Both are tested
on a whole Linux system in QEMU ([api-design.md](api-design.md), section 36):
the order, a hung or crashing program, a crashed kernel, a reboot that hangs,
power cuts, a full disk and a network that comes late. **Your system's own
watchdog and services still need your own test.**

**Don't make the unit wait for the network** (`network-online.target`). In that
test, systemd held the program back for as long as the network was missing, for
up to two minutes. The client waits by itself, and is watched meanwhile.

**Not an example yet.** Any other order, an update included, is only logged. Planned, each
with a design of its own first:

1. **Update,** with signed software, two places, a trial and the way back,
   with section 9's list as its tests: first in QEMU, then on the boards.
2. **The system monitor** (section 5), and its counterpart in the test cloud,
   as an option that is off by default.

Updating itself stays outside the client (requirements, "Out of scope").
