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

### A TPM can lock the device out

**A TPM may count a power cut as a wrong PIN,** if it wasn't told to shut down and a key with a PIN
was used since it started. After too many it refuses the key, and a device that can't use its key can't connect: no
order and no update reaches it. The client uses its key at each connection, so every power cut counts,
and so does every reset by the hardware watchdog. In our test the third cut was enough, with an
emulated TPM's own limits. A real chip's are its maker's: look them up.

It heals only while the power is on, and slowly. The log says `identity.failed` with `check`
`login` and `error` 164 (`CKR_PIN_LOCKED`), but only someone at the device can read it.

**Set the TPM up in the factory,** after the identity is in it:

1. **A random PIN,** 128 bits. Then the limits aren't needed against guessing.
2. **Generous limits:** such as 1,000 failures, with one forgotten every 10 s
   (`tpm2_dictionarylockout --setup-parameters --max-tries=1000 --recovery-time=10 --lockout-recovery-time=86400`).
3. **A lockout password** (`tpm2_changeauth -c lockout`), different for each device, which you keep or throw away.
   Without one, whoever becomes root can erase the identity for good. With it thrown away, the limits can never be
   changed again.
4. **An orderly shutdown** (`tpm2_shutdown --clear`) before the power goes.

`tests/linux_vm/test_tpm.py` does these steps, then cuts the power ten times and crashes the kernel. **Do the same with
your own chip.** A secure element or another token may have a counter of its own: ask its maker what a power cut does to it.

## 3. A small interface

Two operations are enough: **update** to a named version, and **restart**.
Every other one is more to secure, test and keep working.

- **The message says which, the device decides whether.** It names a
  version. The device takes the software only from where it was built to look, and
  only if the maker's signature on it is valid.
- **Never a script or a shell command** in the message: that gives the whole
  device to whoever can publish one.
- **Do each order once.** Give it an ID, and keep the last ones done in
  storage. With QoS 1 the same message can come again.
- **Limit how often an order restarts the device,** whatever its ID. The ID
  stops only the same order. Whoever may publish maintenance, or a fault in the
  back end, can send a new ID each time. The device then never does its work,
  wears out its flash and empties its battery. So:
  - Do the first ones at once, as they may be the cure, and then few, such as
    three and then one an hour.
  - Keep the count in storage, or the restart clears it. Without storage, refuse
    an order that comes soon after a start, such as within ten minutes.
  - Only the time that the device runs gives one back, never a message.
  - Refuse what comes too early, rather than keep it for later. Say so in the
    health report, which a held device may send too.
  - Give updates a limit of their own. Each one downloads and writes the whole
    software, but with one limit for both, someone could use it up with restarts
    to keep a repair away.

  [command-guide.md](command-guide.md) has the same two rules, once and not too
  often, for your own commands.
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
- **Let something that can't hang with the client judge it.** On Linux that is a small
  program that a timer starts, and that needs only the time of the last answer. On
  a microcontroller it may be the client's own loop, if the hardware
  watchdog resets the device when that loop stops.
- **One rule: any answer to this device counts,** whatever it says: a check's, a
  registration's `stored`, `hold` or `refused`, and the server's refusal of the
  device. Then a held or refused device never restarts for being that, and
  one whose connection is truly broken is still cured. A server that is
  busy is no answer.
- **A held device may not publish a check** (cloud-guide.md, section 2). The client also
  tells the application only the first `hold` in a row. So after a day without a new
  answer it connects again, and the new connection's `hold` is one.
- **If the count can't be stored, always wait the longest time.** Otherwise a broken
  flash turns the monitor into a loop of restarts.
- **Measure time with a clock that only runs forward,** not the date, which can jump.
  Mind its wrap, too: in our tests a time read a few milliseconds too early counted
  as 49 days of silence, and restarted a healthy device.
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

### The way back must be pristine

Going back by itself is only safe if the old software is **exactly what you
signed, in its totality.** Otherwise the device goes back to something nobody has tested,
or that an attacker has prepared.

- **Never write to it while it runs:** a read-only system, with the data elsewhere.
- **Keep all that decides its behaviour with it:** programs, start-up files, trust anchors. A script
  or a setting on the data partition that replaces part of it breaks the promise.
- **Check it before you rely on it,** against the hash recorded at its installation. Against an attacker with full
  rights on the device, only a start that checks each step's signature helps (secure boot).
- **Going back is a downgrade.** See the next part.

### Going back, or preventing it?

The same way back that rescues a device can bring back a version with a critical
vulnerability. Interrupting the trial, or a few starts, may be enough. Both needs are real, and no
setting serves both, so decide it for your product, and again as its threats change.

| Choice | Gives | Costs |
|---|---|---|
| **The old version always stays** | The best rescue, also from faults that show late | Every old fault stays within an attacker's reach |
| **The new version decides,** by the lowest version it allows; the reference application's planned way | A rescue after an ordinary update, none after a security fix | You must raise the minimum with each such fix. Someone with full rights on the device can undo it |
| **Going back only by someone at the device,** with a local setting or a button | A rescue that no one can trigger from afar | A visit. Whoever can touch the device can use it too, so not below the minimum |
| **Strict prevention:** a number in hardware that only goes up, checked at each verified start | An old version never starts again, whoever asks | A bad new version that passed its trial can only be replaced by a newer one. A number raised too early locks the device out for good |

- **Raise the minimum only after the trial.** Until then the old version is the only way back, even
  if it has the fault that the update repairs.
- **The stricter the choice, the better the trial must be:** it is the last moment at which
  a mistake can be undone.
- **Expect to need more strictness over a long life.** If the hardware can count upwards safely,
  choose it early, even if you don't use it at first.

### When is a signature still valid?

A signature shows who signed. Whether it should **still** count needs a notion of time, and a device
often has no time it can trust. Choose by your own threats: the wrong choice
opens an attack, or adds complexity and a new way to lock devices out, for little benefit.

| Approach | Stops | Risk that stays | Complexity |
|---|---|---|---|
| **Signature and lowest allowed version,** no expiry | Foreign software, and old faults below the minimum | A stolen key signs until an update replaces it. A device can be kept on its version unnoticed, unless the cloud looks at what it reports | Low. No clock can lock the device out |
| **Expiry, judged by the time of signing** | Also honest mistakes: signing with a certificate that has run out | The same: whoever has the key also writes the time | Low |
| **Expiry, judged by an unprotected clock** (plain NTP, or a clock that resets) | A thief, only until they can set the clock | Whoever controls the network sets the date: back to revive an expired key, forward to block every update | Medium, for **little benefit: avoid it** |
| **Expiry, judged by a secure clock** (battery-backed, set only from an authenticated source, never backwards) | A stolen key, once its certificate has run out | A flat battery or a late renewal locks devices out. It needs a way out that is tested | High: hardware, a time service, and renewals for the product's whole life |
| **A list of revoked keys** | A stolen key, once the list arrives | Whoever controls the network can hold the list back. The list itself may expire, and then blocks updates | Medium to high |
| **A short-lived signed statement of the current version,** bound to a number the device chose | Also an attacker who holds updates back or repeats an old answer, without a clock on the device | A signing service that is online and must be protected and kept running | High |

**Which one?**

- **A sensor in a network you control, with the key in an HSM:** the first or second. The effort
  goes into protecting the key and into raising the lowest version.
- **A device that others can reach, or one of a very large fleet:** the same, plus a rehearsed
  replacement of the signing key by an update. Let the cloud raise an alarm when
  devices stay behind.
- **A device that affects safety, or is under rules that demand it** (medical, energy, payment): a
  secure clock or the signed statement may be mandatory. Plan it into the hardware from the
  start, as it is hard to add later.

Whichever you choose, **test it with the clock at 1970, years ahead, and with a certificate that has
run out.** Check the download too: an HTTPS client may refuse the server for a wrong date
even if the signature's check doesn't care.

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

- cut the power at every step of an update, and early in a start;
- cut it more often than the key store allows wrong PINs, right after the device connects (section 2);
- damage the boot loader's state;
- compare the old software, byte for byte, before and after a trial;
- update with the clock at 1970, and years ahead;
- fill the storage, stop every other service, and then update;
- hang the application, and then the operating system: does it come back?
- offer a damaged, a wrongly signed, a too old and a wrong model's software;
- offer signed software that works but can't connect: does the device go
  back by itself?
- update and restart while the device is held;
- send the same order twice, and an expired one;
- send a hundred orders to restart, each with a new ID: how often does the device
  restart, and can it still be updated?
- with a system monitor: stop only the cloud's answers for a simulated month,
  and count the restarts. Then hold and refuse the device: it never restarts for
  that. And break only the device's side: it comes back.

## 10. The reference applications

**The restart is an example to copy,** on Linux and FreeRTOS:

| What this guide asks | Where |
|---|---|
| An order done once, by its ID, and not too often (section 3) | `app/ref_maint.h` |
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

**Four more traps the tests found,** each of which would have cost devices:

- **`StateDirectory=` in the unit requires the partition behind it.** With a damaged data partition,
  systemd never started the program, and the device was out of reach. Wait for the
  partition, but don't require it (`WantsMountsFor=`), and make the folder at installation.
- **A short wait for that partition loses it to one slow start.** With 5 s in `/etc/fstab`
  (`x-systemd.device-timeout=`), the disk often came too late on a slow machine: the program ran without
  its saved configuration, and stored nothing until the next restart. Wait much longer than your slowest
  start needs, 30 s in `boards/linux-vm`. Only a device whose partition is really gone
  then waits that long before it connects.
- **`systemctl reboot` asks logind first,** over D-Bus. With a broken logind the restart waited 25 s and
  more. The unit starts `reboot.target` instead, and restarts also with D-Bus hung.
- **A mounted partition read through the kernel isn't the disk's content,** also when it is
  read-only. A check that the old system is unchanged must read the disk itself (`O_DIRECT`).

**Two more, before Linux even runs:**

- **A boot loader that stops at its prompt** needs a visit, and lets whoever has the serial port start anything.
  Let it try every system that may start, then reset. Damage its state in every way you can think of, and test it.
  Decide what it does when the state is lost: the example starts what it can, **which may be the older version.**
  With strict downgrade prevention (section 6), refuse that instead, and accept that such a device needs a visit.
- **The firmware below it can hang too.** The one in QEMU does, once, after a power cut early in its start. Only a hardware watchdog
  that runs **from power-on, before any software,** ends that. One that Linux starts comes too late. Ask for it when you choose
  the board, and cut the power there many times: our tests don't cover your firmware.

**The signed update is an example to copy, on Linux** ([api-design.md](api-design.md), section 38), with
RAUC, GRUB and two system partitions:

| What this guide asks | Where |
|---|---|
| A version is ordered, never an address (section 3) | `app/ref_maint.h` |
| The program that faces the network has no rights: a small one installs (sections 2 and 3) | `app/linux/iotc_update.c`, its unit and its socket |
| Written beside the running system, signed, for this model, not too old, and what was ordered (section 6) | RAUC's `system.conf` in `boards/linux-vm`, and `iotc_update.c` |
| On trial until it can be updated again, then back by itself (section 6) | `iotc_update.c`, `boards/linux-vm/grub.cfg` |
| A pristine way back, retired after a security fix (section 6) | the same; the read-only system of `boards/linux-vm` |
| What became of it, in the next registration | `update` in the application's section |

The tests are section 9's list (`tests/linux_vm/test_update.py`). **It isn't secure boot,** and
your boot loader, disk and key handling are your own to test.

**The system monitor is an example to copy,** on Linux and FreeRTOS, and **off by default**
([api-design.md](api-design.md), section 39). Read section 5 before you switch it on.

| What this guide asks | Where |
|---|---|
| The check, any answer counts, and rare restarts (section 5) | `app/ref_monitor.h`, for both, with a simulated year of silence in its unit tests |
| Something that can't hang judges it | Linux: `app/linux/iotc_monitor.c`, its settings and its timer. FreeRTOS: the loop that feeds the watchdog |
| The program and the network restarted before the system | Linux only: `services` in `iotc-monitor.conf` |
| A dangerous moment puts a restart off, for a day at most (section 7) | Linux: the file `/run/iotc-monitor.wait`. FreeRTOS: `dangerous_moment()` |
| Why it restarted, and how often in a row | `monitor` in the application's section ([cloud-guide.md](cloud-guide.md), section 5) |

On Linux it takes two steps, `systemctl enable iotc-monitor.timer` and
`--monitor-check 43200 --monitor-record /update/monitor` in the options. With only the first, nothing happens.

**The signed update on FreeRTOS is an example to copy too** ([api-design.md](api-design.md), section 40), with
MCUboot as the boot loader and two places in flash:

| What this guide asks | Where |
|---|---|
| A version is ordered, never an address (section 3) | `app/ref_maint.h` |
| Fewer things to depend on than an update needs elsewhere: no second connection, server or trust anchor (section 2) | The image is read over the MQTT connection the order came by: `app/ref_fetch.h`, five rules |
| Written beside the running version, signed, for this model, not too old, and what was ordered (section 6) | `app/freertos/fw_update.c`, with MCUboot's own check, and then the boot loader itself, `firmware/bootloader` |
| On trial until it can be updated again, then back by itself (section 6) | the same. The boot loader notes the trial **before** it starts |
| A pristine way back, retired after a security fix (section 6) | Each version runs where it was written, and nothing is ever moved; a signed counter |
| A start that hangs at once is cured (section 4) | The boot loader starts the watchdog |
| The CAs it trusts are signed with it, and an update changes them (section 6) | The build's option `IOTC_FW_CAS`: up to four certificates. Any in the settings are then ignored, and logged as `app.cas_ignored`. Without the option, those in the settings count, as in the tests |

The tests are section 9's list too (`tests/firmware/test_update.py`, `test_update_trial.py`, `test_bootloader.py`).

**What you must decide or do yourself:**

- **The boot loader can't be updated in the field.** A fault in it stays for the device's life. Keep it small, and test
  it harder than anything else.
- **Make your own keys.** The build makes keys for its tests, in a folder that is deleted with it. The boot
  loader takes two public keys: keep the spare's private key somewhere else. A stolen key can't be shut out from afar.
- **Leave the factory with a confirmed version.** One that isn't confirmed is on trial, and with no other
  version to go back to, the device may be left with none.
- **Protect the boot loader and the counter in the chip,** and close the debug port. The example doesn't: QEMU can't show it. Without
  that, someone with the board in their hands installs what they like.
  Software that was taken over can replace the boot loader too. How one chip does it, and in which order at the factory: [api-design.md](api-design.md), section 41.
- **The trial's time limit is kept by the version on trial,** in the loop that feeds the watchdog. Software that feeds it
  and has lost the limit isn't caught. If your chip has a timer for it that the software can't stop, use that.
- **No way back by hand.** An older version is always refused, also at the device. If your service needs one, weigh it as section 6 says.
- **Raise the counter only for a security fix.** From then on the old version isn't a rescue any more.

Updating itself stays outside the client (requirements, "Out of scope").
