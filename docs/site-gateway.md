# A site gateway: an architecture for integrators

**Status:** a draft of 2026-12-29. No product of it exists, and the reference (section 13) has a part of it. Each part says whether it was **tried** in an experiment (section 12) or is
**design** only.

**For** the integrator who designs a site, such as a substation or a power plant, where one or two capable Linux devices connect many
FreeRTOS devices to the cloud. You know MQTT and TLS, and have read the [forwarder guide](forwarder-guide.md). The FreeRTOS devices run this
client, with unchanged firmware unless a section says otherwise.

It shows how such a site can keep its data through long outages, survive the loss of a gateway, and stay safe if a gateway is broken into. It isn't
a certified design, and no part of it may be what keeps people safe: that belongs in the devices and in the plant's own protection.

## 1. First: do you need it?

**A simpler way may be enough.** The Linux device can pass on the devices' own encrypted connections, inside an encrypted tunnel of its own. It then
needs no trust, no local broker, and nothing new in the cloud but the tunnel's end. [site-connectivity.md](site-connectivity.md) compares the two.

Choose the gateway in this document if at least one of these is true:

- Readings must survive an outage of hours or days, and the devices can't store them.
- The site must go on working locally without the cloud.
- What crosses the site's border must be inspected there.
- The number of connections is what limits your cloud.

**What it costs:** the gateway reads and carries everything, so it becomes the site's most valuable target. Somebody must keep it up to date for as long as
the site runs. If nobody will, choose the simpler way.

## 2. Seven rules that the design follows

1. **The cloud decides, the site carries out.** Which devices belong to the site, and what they may do, comes from the cloud, also when it is used without it.
2. **Everything is checked twice:** in the gateway, and again in the cloud. Neither relies on the other.
3. **Data waits, management doesn't.** Readings go to a disk and follow when they can. Registrations, settings and commands never queue behind them.
4. **What acts on the world is proven from end to end.** The gateway can delay a critical command, but not invent, change or repeat one.
5. **Genuine isn't the same as approved.** A certificate proves what a device is. A list says that it belongs here.
6. **Two active gateways do no harm.** So nothing depends on a perfect decision about which one is the master.
7. **Content is carried, never rewritten.** What a device sent reaches the cloud byte for byte, or its signature is worth nothing.

## 3. The parts

```mermaid
flowchart LR
    subgraph Site
        D[FreeRTOS devices] -->|mutual TLS| M
        subgraph G[Gateway 1]
            M[(Local broker)] <-->|management| F[Client and forwarder]
            M -->|readings| S[(Store on disk)]
            S <-->|batches and their answers| M
            P[Site program] -.->|access rules| M
        end
        G2[Gateway 2, the same]
        D -.->|if gateway 1 fails| G2
    end
    F -->|one mutual TLS connection| B[(Cloud's broker)]
    G2 --> B
    B <--> U[Site service]
    U <--> E[Back end]
    K[Signing service] --> E
```

| Part | What it does | Where it comes from |
|---|---|---|
| **Local broker** | Meets each device with mutual TLS, and lets it use its own topics only | Mosquitto or another MQTT 5 broker |
| **Forwarder** | Carries topics between the local broker and the cloud, in the client's one connection | This repository, unchanged |
| **Store** | Writes readings to disk, sends them in batches, and deletes them when the cloud has them | You. About 40 lines in our experiment |
| **Site program** | Keeps the pack list (section 6.2), writes the broker's rules from it, reports the site's state | You |
| **Site service** | In the cloud: knows which device is at which site, opens batches, checks everything again | You |
| **Signing service** | In the cloud, or at the customer's: signs critical commands with a key that nothing else can use | You, if you need section 7 |

**Keep them apart on the gateway.** Each part runs as its own user, and has its own name and rules at the local broker. The store can read readings and
write batches. It can't send a command to a device, and neither can a program that somebody installs later.

## 4. Names and identities

| Who | Identity | Used for |
|---|---|---|
| A device, `SN-0001` | Its IDevID | The connection to the local broker |
| A gateway, `GW-0001` | Its own IDevID, with the key in its TPM. Never shared with the other gateway | The connection to the cloud, **and the local broker's certificate:** it shows the devices whom they talk to (section 6.1) |
| The site, `site-12` | None: it is an entry in the cloud's database | Which gateways and which devices belong together |

**The namespaces make it possible.** The forwarder's local namespaces are a setting that only you can make (FWD-26). Set to `d2c/` and `c2d/`, they carry the devices'
own topics, and the firmware needs no change. **Tried.**

```text
at the device     d2c/SN-0001/register
in the cloud      d2c/GW-0001/fwd/SN-0001/register

in the cloud      c2d/GW-0001/fwd/SN-0001/cmd
at the device     c2d/SN-0001/cmd
```

- **They are also the border of trust.** With this setting, whoever speaks for the cloud reaches every topic of every device at the site. The default setting,
  `cloud/out/` and `cloud/in/`, reaches none of them. Don't use this one on a gateway that only collects data.
- **Every message says how it came:** the gateway's name is in the topic, and the cloud's broker lets no gateway use another's.
- **Reserve the name `site`** for the gateway's own messages, `d2c/site/...`. No device may ever have it as its serial number.
- **AWS IoT Core allows 7 slashes** in a topic, and firmware pieces use all of them. Add no level.

## 5. Buffering: using a large gateway

### 5.1 Why a program of its own, and not the broker's queue

A broker can queue messages for the forwarder, and for a short outage that is enough. For hours or days it has three faults:

- **Management starves. Tried:** with 1,000 waiting messages, a device tried to register 6 times in 45 s, and nothing arrived. The forwarder drops QoS 0 while its window is full
  (FWD-16), and registrations are QoS 0.
- **It drains slowly.** One by one, at 16 messages in flight and a round trip of 300 ms, about 53 messages a second pass.
- **It lives in memory.** Mosquitto took 544 bytes of RAM for a message of 200 bytes, and wrote its file as a whole.

**So readings take another way.** The forwarder's rules leave them out. The store reads them from the local broker, writes them to disk, and sends batches
through the same forwarder:

```mermaid
sequenceDiagram
    participant D as Device
    participant M as Local broker
    participant S as Store
    participant C as Site service
    D->>M: d2c/SN-0001/telemetry (QoS 1)
    M->>D: PUBACK
    M->>S: the same
    S->>S: write and sync to disk
    S->>M: PUBACK
    Note over S: a batch, 4 in flight at most
    S->>C: d2c/site/batch, by the forwarder
    C->>C: store each reading once, commit
    C->>S: c2d/site/ack {id}
    S->>S: delete the batch
```

**Tried,** with a forwarder limited to 10 messages a second: 5,000 readings were stored while the link was cut. When it was back, a new device registered in 0.2 s, and all 5,000 readings arrived in 0.6 s, in
40 batches. One batch came twice, as it may.

### 5.2 The rules of the store

- **Delete only on the cloud's own answer,** sent after its database has committed. The broker's PUBACK says only that the broker has it.
- **Every reading has a lasting ID:** the gateway's name, the store's own name, and a counter that never starts again. A new disk is a new store, or its first readings would pass for old ones. The cloud keeps each ID once, so a batch may be sent again at any time.
- **Every reading has the time it was received,** from the gateway's clock, and whether that clock was set. The devices' own readings may carry none.
- **Carry the payload as bytes** (rule 7), such as a byte string in CBOR. Our experiment read and rewrote the JSON, which a real store mustn't.
- **Batches fit the forwarder's largest message,** 16 KiB by default. We used 14,000 bytes.
- **New readings go before old ones,** and the old ones never fill the modem. Otherwise nobody can watch the site live after an outage ([site-contract.md](site-contract.md), section 4.7).
- **A few batches in flight, never the whole window.** This is what leaves room for management. We used 4 of 16.
- **A batch that the cloud refuses** is set aside and reported. Otherwise one bad reading blocks all that follow.
- **Messages and settings of the devices never go into the store:** registrations, configuration, health, replies, firmware requests. An old registration is worse than none.

### 5.3 Three classes

| Class | What | Way | In a long outage |
|---|---|---|---|
| **Management** | Registration, configuration, health, replies, firmware pieces | The forwarder, at once | Dropped. The devices ask again |
| **Alarms and the newest values** | What an operator is waiting for | The store, first in the queue | Kept longest |
| **History** | All other readings | The store, oldest first, with the rate that is left | Kept as long as there is room |

After an outage the operator then sees the present at once, and the past fills in behind it. **Design:** our experiment had one class of readings.

### 5.4 How large

**Calculated** for 100 devices with a reading of 200 bytes every 10 s, so 10 a second. On disk we measured 228 bytes for each.

| Outage | Readings | Disk |
|---|---|---|
| 1 day | 864,000 | 0.2 GB |
| 7 days | 6 million | 1.4 GB |
| 30 days | 26 million | 5.9 GB |

**So storage is hardly ever the limit: the way out is.** The time to send one day's backlog, at a round trip of 300 ms, with new readings arriving meanwhile:

| | Readings a second | One day's backlog |
|---|---|---|
| One by one, through the forwarder's window of 16 | 53 | 5.5 hours |
| In batches of 58, 4 in flight | 770, which needs a modem that sends 1.5 Mbit/s | 19 minutes |
| The same on a modem that sends 1 Mbit/s | about 500 | 28 minutes, and the modem is full |

- **Leave the modem room:** give the store a limit below what the modem can send, or management waits in the modem's queue instead.
- **Batches are cheaper too.** AWS counts a message [in steps of 5 KB](https://aws.amazon.com/iot-core/pricing/). The example's 10 readings a second cost about $315 a year one by one, and $16 in full batches, at
  $1 a million. In normal operation, sending a batch every few seconds gives most of that.

**What an expensive gateway buys:**

| More of | Use it for |
|---|---|
| **Disk** | Longer outages, or a full copy of the last months that a technician can read on site |
| **RAM** | Fewer, larger writes, which spare flash. What is in RAM only is lost in a power cut, so the seconds between writes are your decision |
| **Processor** | Checking content against schemas, summaries, compression, local displays and alarms |

### 5.5 What can still be lost

- **A power cut in the gateway.** A device has its PUBACK from the broker a moment before the store has written the reading. Normally that is a fraction of a second of readings. A backed-up power supply that lets the gateway
  shut down closes the gap.
- **A store that stands still.** The broker then queues for it, up to the broker's own limit (forwarder guide, section 4), and drops the rest silently. Watch the store, and restart it.
- **A full disk.** Decide before it happens: drop the oldest history, thin it out, or stop taking new readings. Never drop alarms first. Report 50%, 80% and full.
- **A worn-out disk.** An SD card is a poor place for this. Use an industrial SSD or eMMC, write once a second and not for each message, and report the disk's wear.

## 6. The local broker

- **Mutual TLS with the devices' IDevIDs.** Each device may use its own topics only, as the [cloud guide](cloud-guide.md), section 2, asks of a cloud's broker.
- **Held means held here too.** A device that isn't released may register, report and be updated, and nothing else.
- **A device that isn't on the cloud's list can say nothing and hear nothing,** and is reported. Let it connect all the same: refused at the door, it may wait for hours after its approval ([site-contract.md](site-contract.md), section 5.5).
- **Limits for each device:** rate, message size, connections. In the cloud the site is one connection with one limit, so one faulty device can use up everybody's share. **Stop it here.**
- **A short keep-alive costs nothing on the local network.** With 30 s instead of 300 s, an idle device notices a dead gateway within a minute. Only the ones that go through the modem cost data.
- **No listener without TLS on the site's network.** The forwarder and the store use the loopback address, and each still has its own name and rules.

### 6.1 Its certificate: the gateway's own IDevID

The devices check their broker's certificate and name, and can't turn that off. **The simplest strong answer is the identity that the gateway has already.** The vendor allows its IDevID to
act as a server too, and the devices trust the vendor's gateways. No certificate service, no renewal, and nothing that expires during an outage.

**Tried** with today's client and unchanged firmware. It works if the vendor sees to four things when it issues the certificates:

| | Why | Without it |
|---|---|---|
| **A CA for gateways only,** and the devices trust that one, not the vendor's root | A sensor's IDevID comes from the same vendor | A sensor's certificate that had the right name was accepted, when the devices trusted the root |
| **A DNS name in the certificate,** such as `gw-0001.gw.vendor.example`, beside the serial number | The client compares the name it was given. The site's DNS answers it with the gateway's address | Refused, if the certificate has other names only, such as the hardware module's |
| **Use as a server is allowed:** `serverAuth` and `clientAuth` in the extended key usage, or no such field | One certificate serves both connections | Refused |
| **The key can't leave the TPM** | The certificate never expires, and the devices check no revocation (TLS-11) | A stolen key poses as this gateway for ever |

So it is a decision for the factory: gateways that are in the field already may have certificates for clients only.

**The devices must also expect one certain gateway.** Every gateway of the vendor has a genuine certificate, and anybody can buy one. In the test, a second genuine gateway was refused,
because the device expected the first one's name. The names in the device's settings are its list of approved gateways: one, or several (`names` in `iotc_trust_t`).

**When you need a certificate of the site's own instead,** signed by your cloud and renewed (an LDevID, in the standard's words):

- gateways and devices come from vendors that don't trust each other's CA;
- the customer accepts only its own CA;
- a hot spare must show the same name (section 8.3).

It must then outlive your longest outage with a margin, or the whole site stops when it expires.

**Not tried:** the broker using a key in a TPM. Mosquitto's manual offers OpenSSL's engines for it, which OpenSSL has replaced with another interface since. Try this first.

### 6.2 The pack list: who belongs together

IDevIDs say *what* each one is. The **pack list** says *that they belong together:* the serial numbers of this site's gateways and devices. Both ends need their part:

| List | Kept by | Stops |
|---|---|---|
| **Approved devices** | Each gateway, and again the cloud | A genuine device that isn't this site's: bought, stolen or put in by mistake |
| **Approved gateways** | Each device | A genuine gateway that isn't this site's |

The idea is in the standards too: [RFC 8995](https://www.rfc-editor.org/rfc/rfc8995), which brings new devices into a network by their IDevIDs, admits them against an "acceptlist" (its section 5.3).

**Who approves:**

- **The cloud,** normally. It knows from the order which devices were delivered to which site, so the list is there before the devices are.
- **A technician on site,** when the cloud can't be reached, or a broken device is changed at night.

**This client's configuration model fits both.** The list is a *domain* on the gateway: the cloud sets it, and a technician may edit it on site with a
[signed licence](config-reconciliation.md) that the gateway checks without the cloud. The cloud then sees the edit, with who made it, and adopts it or takes it back.

```mermaid
sequenceDiagram
    participant D as New device SN-0042
    participant G as Gateway
    participant T as Technician
    participant C as Cloud
    D->>G: connects, proves its IDevID
    G->>G: genuine, but not on the list: carries nothing, and notes it
    T->>G: which devices are waiting?
    G->>T: SN-0042, with its model and since when
    T->>T: compares with the label on the device
    T->>G: approve SN-0042, with a signed licence
    D->>G: registers again within 5 minutes, works at the site
    G->>C: the list was edited here, by this licence
    C->>G: adopted, or taken back
```

**Its form,** and what each side does when it changes, is in [site-contract.md](site-contract.md), section 5.

**Rules that keep it strong:**

- **Nobody types a serial number.** The device has proven it, and the technician only compares it with the label.
- **Never approve everything that happens to be there,** nor open a time in which anyone may join.
- **The technician admits a device to the site. Only the cloud releases it** for the cloud, as every other device.
- **Taking a device off the list ends its connection,** and not only its next one. With certificates that never expire, the list is the only way to shut somebody out.
- **An empty or unreadable list admits nobody,** and the last good one stays in use.
- **The licence is short-lived,** for this gateway and this domain only.

**Changing the gateway is the hard case:** the devices expect the old one, and could get a new list only through a gateway that they trust. So put the gateway on the shelf on their list from the start.
Otherwise a technician must change the setting in each device. A list signed by the cloud, which a device takes from anybody, solves it as well. The standard has that too, as *vouchers*.

**Tried:** Mosquitto with a list. A device that wasn't on it could connect, but all its messages were refused. Once it was added and the broker had read the list again, its messages passed, and neither
device lost its connection. **Built** in the reference site: the list as a domain, from the cloud to the broker. **Design:** the technician's part, and changing a device's list from the cloud. Today the application gives it to the client at the start, and a wrong one cuts the device off.

### 6.3 What the two give together, and what they don't

**Good IDevIDs and a good list answer "who may talk to whom" fully, with little to run.** For many sites that is enough.

They don't help against **an approved gateway that is broken into:** it is still genuine, and still on the list. Hardening (section 9.3) makes that harder, and signed commands limit what it can do.

## 7. Signed commands

### 7.1 Which threat they answer

Without them, whoever takes over the gateway can send any command to any device at the site. TLS doesn't help: it ends in the gateway. With a signature that the **device** checks, the gateway is
a messenger.

They also help without a gateway: against somebody who has taken over the cloud's broker, or an account in the back end, but not the signing key.

**Electricity utilities know the idea:** [IEC 62351-5](https://webstore.iec.ch/en/publication/65511) secures the messages themselves for the protocols of IEC 60870-5, not only the connection. What follows takes the idea to MQTT.
**It doesn't comply with that standard.** If your customer requires it, ask them which parts, and for which protocol, before you design.

### 7.2 A signature alone isn't enough

A gateway that can't forge a command can still **keep** a genuine one, and deliver it when it does harm: "close the breaker", an hour later, with somebody working on the line.

| Against an old command | Holds against a hostile gateway? |
|---|---|
| **An expiry time** | **No.** The devices take their time from the site, and so from the gateway |
| **A counter** in the device's flash | Against repeating: yes. Against delay: no |
| **The connection's registration number** (`req`) | Partly. It has 32 bits, and the gateway can keep a device on one connection as long as it likes |
| **A fresh number from the device, and the device's own timer** | **Yes, both.** It costs one more round trip |

### 7.3 Two steps for critical commands

The last row is the pattern that operators know as *select before operate*:

```mermaid
sequenceDiagram
    participant O as Operator
    participant K as Signing service
    participant G as Gateway
    participant D as Device
    O->>K: open breaker 3 at SN-0001
    K->>G: select, command 8f21
    G->>D: passed on
    D->>D: 128 random bits, a timer of 10 s
    D->>G: ready, 8f21, the random number
    G->>K: passed on
    K->>K: may this operator do this, now?
    K->>G: operate, signed with the random number in it
    G->>D: passed on
    D->>D: check signature, own serial, number, timer
    D->>G: done, signed by the device
    G->>K: passed on
```

- **The signature covers everything that matters:** the device's serial number, the command's ID, the action with all its values, and the device's random number. What isn't signed isn't obeyed.
- **The random number works once.** It is forgotten when it is used, when the timer ends, and at a restart. The device needs no clock and writes nothing to flash.
- **One at a time.** A new *select* replaces the open one, so that nobody can fill the device's memory.
- **The timer must fit your network:** longer than two slow round trips. If the link is slower than that, the command fails safely, and the operator sees it.
- **The device signs its answer,** with a key that isn't its TLS key. Otherwise a gateway can report a breaker as open that is closed. The same holds for the few readings on which people base such decisions.

**The format:** [COSE_Sign1](https://www.rfc-editor.org/rfc/rfc9052), with ECDSA on P-256. The device has the algorithm already: it checks signatures on firmware. It must refuse any other algorithm, whatever the message says.

### 7.4 What must be signed

| | Signed? |
|---|---|
| Commands that move something, switch something, or turn a protection off | **Yes, in two steps** |
| Settings that have the same effect, such as an alarm's threshold | **Yes.** Otherwise a setting is the way round the signed command |
| Changing the signing keys | **Yes.** Simplest: they are part of the firmware |
| Firmware | It is already, and the device checks it itself |
| An order to restart or update | Your decision. A gateway can cut the device off anyway |
| Showing something, asking for a report | No |

### 7.5 The keys

- **The private key is in an HSM or a key service** that only the signing service may use. If the back end can sign what it likes, the signature proves little. In the strictest case the customer holds the key, and you can't command their plant.
- **The signing service decides itself** whether this operator may do this to this device. It keeps a record that the back end can't change, and for the worst commands asks a second person.
- **Each device knows two public keys,** the present one and the next. So one can be lost without a visit to each site.
- **One key for each customer or site,** not one for all.

### 7.6 What they don't do

- **The gateway can still withhold everything.** A device must be safe when no command comes.
- **They don't replace the device's own limits.** A signed command that is wrong is still wrong.

**Design:** nothing of this section was built or tried. It can be written in the application, as the client delivers commands unread. **Measure first** how long your processor needs for a signature check.

## 8. A hot spare

### 8.1 What you need, and what it answers

| Level | What | Answers | Doesn't answer |
|---|---|---|---|
| **0** | One gateway | | Any fault stops the site |
| **1. On the shelf** | A prepared gateway with its own identity, known to the cloud but held | A broken device: hours, until somebody has changed it | The backlog on the broken one |
| **2. Hot spare** | Both run, one has the site's address | A fault or an update: seconds | Readings that were waiting on a disk that died |
| **3. Hot spare, mirrored store** | As 2, and each reading is on both disks before it counts as stored | The same, and the dead disk | |

**Level 2 is enough for most.** With the link up, almost nothing waits on the disk. Level 3 matters when a gateway dies *during* a long outage.

**Look at what they share first.** Two gateways on one power supply, one switch, one modem and one antenna are one gateway with two boxes. Put the modem in a router of its own, or give each gateway one, with different operators.

### 8.2 Who is the master: don't invent a protocol

**Use VRRP,** with [keepalived](https://keepalived.org/) for example. The site's address belongs to the active gateway. If it falls silent, the other takes the address within seconds, and the devices connect again to the same address.

```mermaid
flowchart LR
    D[Devices] --> V((The site's address))
    V --> G1[GW-0001, active]
    V -.-> G2[GW-0002, ready]
    G1 <-.->|VRRP| G2
    G1 -->|own identity| C[(Cloud)]
    G2 -->|own identity| C
```

**Both are always connected to the cloud,** each as itself. So the spare is known to work before it is needed, and a TPM key never has to be copied.

| What fails | Who notices | What should happen |
|---|---|---|
| The gateway, or its power | The other one: no more VRRP | It takes the address |
| Its broker, forwarder or store | A check on the gateway itself | It gives the address up |
| Its link to the cloud, not the other's | A check on the gateway itself | It gives the address up |
| **Both links** | Both | **Nothing.** Changing helps nobody. The checks lower a priority, they don't stop the service |
| The network between the gateways | Both think they are alone | **Both are active, and it does no harm** (8.4) |

- **Don't go back by yourself.** When the first gateway returns, the second one keeps the address until there is a reason. Otherwise a gateway that fails every minute takes the site with it.
- **VRRP itself is open to forgery.** [RFC 9568](https://www.rfc-editor.org/rfc/rfc9568) has no authentication. Somebody in the network can take the address, but not pose as the broker: the devices check its certificate. They can only
  stop the site. A cable or a VLAN of its own between the gateways helps, and newer versions of keepalived can
  [authenticate the messages](https://keepalived.org/articles/vrrp-hmac-authentication/).

### 8.3 Which name the spare shows

Two gateways with their own IDevIDs have two names. Three ways to handle that:

| Way | Cost |
|---|---|
| **The device's list has both names** | None: the client accepts any of several names (TLS-12). It is what the pack list needs anyway. **Suggested** |
| The application tries the second name when the first fails | The device takes longer, and it must restart the client |
| Both show a certificate with the site's name | The certificate service of section 6.1 |

**Design:** in our test both gateways had a certificate with the same name.

### 8.4 Why two masters do no harm

This is where most such designs go wrong, so nothing here depends on there being only one:

- **Each has its own connection, identity, disk and counter.** They share nothing that could be damaged.
- **The device decides.** It has one connection, and registers on each new one. **The cloud sends to a device by the way that its latest registration came.**
- **A reading's ID has the gateway's name in it,** so the cloud never takes two readings for one.
- **An old command dies.** What still waits for a device in the first gateway is out of date: it expires, and a critical one has a random number that the device has forgotten.

### 8.5 What the devices and the cloud see

**Tried,** with a switch in place of VRRP, and the first gateway cut off from the cloud: after the change, the device was registered through the second gateway in 0.1 to 0.3 s, and its readings flowed. Nothing was missing, and nothing
came twice. **Five readings that had waited in the first gateway arrived later, after newer ones.**

That will always happen, so in the cloud:

- **Sort by the reading's time, not by its arrival.**
- **"The newest value" changes only if the time is newer.**
- **An alarm rule must know old from new.** A temperature that was too high yesterday mustn't wake somebody today.

**An idle device notices last:** at its next ping. That is another reason for the short keep-alive in section 6.

### 8.6 Mirroring the store

For level 3, the store sends each reading to the other gateway's store too, and acknowledges it only when both have it, or when the other is known to be away. Both may then send it to the cloud, which keeps one, because the ID is the
same. When the cloud has answered, both delete it.

This is easier to reason about than a replicated disk or a broker cluster, which need a decision about who is right after a split. **Design:** not tried.

### 8.7 The spare is also how you update

Update the spare, move the site to it, watch it for a day, then update the other. A gateway that can't be updated without stopping the site won't be updated. And **the two shouldn't get the same new version at the same moment**: they would fail together.

## 9. Security

### 9.1 Each border

| Border | Who proves what | Who decides | What the cloud sees of it |
|---|---|---|---|
| **Device ↔ local broker** | Both, with their IDevIDs | Both, by the pack list: the broker which devices, the device which gateways | Only what the site reports |
| **Gateway ↔ cloud** | Both, with certificates | The cloud's broker: the gateway's own topics only | Everything |
| **Program ↔ local broker** | Its own password or key, on the loopback address | The local broker: only what this program needs | Only what the site reports |
| **Gateway ↔ gateway** | A network of their own. For level 3, mutual TLS | | Changes of the active one |
| **Person ↔ gateway** | A personal account, never a shared password | Few rights, for a limited time | Each login, reported at once |
| **Person ↔ plant, by the cloud** | A strong login | The signing service, for what is critical | The record of section 7.5 |

### 9.2 If a gateway is broken into

| The attacker | Without section 7 | With it |
|---|---|---|
| Reads the site's data | Yes | Yes |
| Invents or changes readings | Yes | Not the signed ones |
| Sends critical commands | **Yes** | **No** |
| Stops everything | Yes | Yes |
| Installs their own firmware in a device | No: the device checks its signature | No |
| Reaches another site | No: the cloud's broker keeps each to its own topics | No |

**The answer must be ready before it happens:** the cloud shuts the gateway out, the spare takes over, the devices' lists lose the old one, and somebody brings a new one. Practise it once.

### 9.3 The gateway itself

- **It starts only signed software,** and its keys are in a TPM.
- **Its disk is encrypted** with a key that the TPM gives out only to that software. The store may hold weeks of the plant's data.
- **It is updated often,** with a way back ([maintenance guide](maintenance-guide.md)), for the whole life of the site.
- **It doesn't route.** Nothing passes from the devices' network to the internet, or to the plant's own network.
- **It has nothing it doesn't need:** no desktop, no compiler, no open USB port, no remote access beside the one that is recorded.

### 9.4 What the cloud must be told

What the cloud can't see, it must be told, or it controls a site it doesn't know. The site program reports, and the cloud alarms when a report doesn't come. The first four are a message of their own ([site-contract.md](site-contract.md), section 6):

- the pack list and the rules that are really in use, and who edited them on site;
- devices that aren't on the list and came, devices that are on it and never came or are gone, and messages that the local broker refused;
- the age of the oldest reading in the store, how full it is, and what was dropped;
- which gateway is active, since when, and why it changed;
- logins, and the versions of the gateway's software.

**It is a report, not a proof:** a gateway that is broken into says that all is well. So compare it with what the cloud can see by itself, such as devices that fall silent or readings that never change.

### 9.5 When the cloud is away for long

The site goes on with the last list, and with what a technician has changed. A device that you have shut out since then still works locally. **Decide in advance** how long that is acceptable. We suggest that the site goes on without an end, says on site that its list is old, and
takes the new list before it sends anything else.

## 10. In the cloud: the site service

It stands between the cloud's broker and your back end. The back end needn't know that a gateway exists. It must:

1. **Know from its own database** which gateways and devices belong to which site. A message that claims anything else is refused, with an alarm.
2. **Take the prefix off, and put it on again** by the way of the device's latest registration.
3. **Enforce held and released** for each device. The cloud's broker sees only the gateway.
4. **Open batches,** keep each reading's ID once, commit, and only then answer.
5. **Check content again,** as if no gateway had.
6. **Keep the way with each message,** and raise an alarm for a device that appears at two sites.
7. **Limit each device,** and each site.

**Holding a gateway holds its site:** the forwarder of a held device forwards nothing. With a spare, move the site first.

## 11. Three sizes

| | **Reference** (section 13) | **An ordinary site** | **A utility** |
|---|---|---|---|
| Buffer | The store, one class | The store with three classes, alarms on its state | The same, mirrored |
| Gateways | One | One, and one on the shelf. Or a hot spare | A hot spare, with separate power and modems |
| Commands | As today | Signed, if they act on the world | Signed in two steps, key with the customer, two persons for the worst |
| Local broker's certificate | The gateway's IDevID | The gateway's IDevID | The same, or one from the customer's own CA |
| Pack list | From the cloud | From the cloud, or a technician with a licence | The same, compared with the plant's own records |
| Gateway's keys | In a software token | In a TPM | In a TPM, with a measured start |
| Tested by | The demo's tests | A week's outage, and a gateway unplugged under load | The same, and somebody paid to break in |

## 12. What was tried

On 2026-12-29, with release 0.8.0: the reference firmware in QEMU and `iotc-ref` with its forwarder, with Mosquitto as both brokers, and a Python program as the store, on one computer. The experiments aren't in the repository.

| Tried | Result |
|---|---|
| Unchanged firmware through the gateway: registration, configuration, telemetry, a command, a signed update of 215 KB | Works |
| The store: 5,000 readings during an outage, then a new device while they drain | Section 5.1 |
| Without the store: 1,000 waiting messages, then a new device | It couldn't register for 45 s |
| A second gateway takes over | Section 8.5 |
| A gateway's IDevID as the local broker's certificate: `iotc-ref` in eight cases, the firmware in two | Section 6.1 |
| A list of approved devices at the local broker | Section 6.2 |
| 200,000 messages of 200 bytes waiting | Mosquitto: 544 bytes of RAM each. SQLite: 228 bytes of disk each |

**Not tried:** real hardware, a mobile network, real VRRP, an outage of hours, more than ten devices, a power cut, a managed cloud, signed commands, a mirrored store, the broker's key in a TPM, a technician's approval, and any attack. The site program was tried later, in the reference ([site-contract.md](site-contract.md), section 10).

## 13. A reference solution: a proposal

**Its purpose** is to show that the case works with unchanged devices, and to be read. It isn't a product to copy, and must say so.

**Where:** in [lean-iot-cloud-demo](https://github.com/mmikki/lean-iot-cloud-demo), which has the back end, the emulated boards and the web page already. A site is one more container, and some of the boards connect to it instead of to the cloud.

| In it | Not in it, and said so |
|---|---|
| One gateway: Mosquitto, `iotc-ref` with its forwarder, and the store | A hot spare |
| The store of section 5, with one class of readings, lasting IDs and payloads as bytes | Priorities, a mirrored store, wear and power cuts |
| The site service, duties 1 to 5 of section 10, inside the demo's worker | Limits for each device |
| The gateway's IDevID as the local broker's certificate, from a CA for gateways only | A certificate service |
| The pack list from the cloud, and the local broker's rules made from it | A technician's approval on site |
| On the web page: which way each device came, and how old the oldest reading is | Signed commands, TPM, hardening |

**What it must show, each as a test:**

1. A board registers, is configured, commanded and updated through the site, with the firmware that the other boards run.
2. The link is cut for a minute: no reading is missing, none is counted twice.
3. While the backlog drains, another board registers at once.
4. A held board is held at the site too, and a board that isn't on the list is refused.
5. A gateway that speaks for a device of another site is refused, with an alarm.
6. The boards refuse a genuine gateway that isn't theirs.

**The steps,** each useful by itself:

| | What | Where |
|---|---|---|
| **1** | Done: the relay with an outer tunnel, [relay-guide.md](relay-guide.md) | lean-c-iot-client |
| **2** | The contract: the site's topics, the batch and its answer, the pack list as a domain. **Drafted:** [site-contract.md](site-contract.md) | lean-c-iot-client, `api/` |
| **3** | The site without the store: tests 1, 4, 5 and 6. **Done:** `iotc-ref --site-dir` leaves the site's domains in files, and the demo's [site.md](https://github.com/mmikki/lean-iot-cloud-demo/blob/main/docs/site.md) describes the rest | lean-c-iot-client, lean-iot-cloud-demo |
| **4** | The store: tests 2 and 3 | lean-iot-cloud-demo |
| **Later, each by itself** | Signed commands in two steps, first in the reference firmware, as they are useful without a gateway too. Then a second gateway with VRRP. A technician's approval | Both |
