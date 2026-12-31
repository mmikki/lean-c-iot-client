# A site behind one Linux device

**Status:** a proposal of 2026-12-29. The first step, A in an outer tunnel, is done: [relay-guide.md](relay-guide.md). Of B nothing is built. What was tried is in
section 8, and it changed the design three times. B in full, for integrators, is in [site-gateway.md](site-gateway.md).

**For** the owner, and for whoever designs a site: a power plant, say, with one capable Linux device that
has the modem, and FreeRTOS devices that reach the cloud through it. The Linux device already forwards
topics for its own programs ([forwarder-guide.md](forwarder-guide.md)).

## 1. In short

- **Both designs need one SIM card, one modem and one antenna.** That is the argument against a modem in each
  device, not between the two.
- **A, the relay:** the Linux device passes on the devices' encrypted connections. It sees nothing, and the
  cloud meets each device itself.
- **B, the tunnel:** the devices connect to a broker on the Linux device, and the forwarder carries their
  topics in its one connection. The cloud meets the Linux device, which vouches for the others.
- **B can carry everything, not only data.** The forwarder's local namespaces are a setting. With `d2c/` and `c2d/`,
  unchanged FreeRTOS firmware registered, took its configuration, answered a command and updated itself
  through it.
- **So the choice can be made for each site, and changed later.** For the firmware, the two differ in a host
  name and a trusted CA.
- **The real difference is trust.** In A the cloud needn't trust the Linux device. In B it must, and in return the
  Linux device can protect both sides. How much that is worth depends on what the cloud can see and control
  there (section 5).
- **A can hide the devices from the internet too.** Inside an outer tunnel, A gives most of B's protection of the cloud, without
  B's trust. It works with unchanged firmware (section 3.4).
- **B needs a program beside the forwarder.** With the forwarder alone, no device could register while a backlog drained. With a store on
  disk beside it, one registered in 0.2 s, and no change to the forwarder was needed (section 4.4).

**Suggested:** A in an outer tunnel first, as it is small and adds no trust. B for sites that need what only it gives
(section 7), with a simple reference in the demo to show that it works.

## 2. What both share

```mermaid
flowchart LR
    subgraph Site
        D1[FreeRTOS device] --> L
        D2[FreeRTOS device] --> L
        P[Local programs] --> L[Linux device]
    end
    L -->|one modem| C[(Cloud)]
```

The Linux device gives the site's network, in both designs:

| It gives | Why |
|---|---|
| **Names** (DNS) | The devices find their server by name. FreeRTOS-Plus-TCP asks the server that its network settings name |
| **Time** (NTP) | A device without a clock takes its firmware's build date, and so accepts an expired server certificate (TLS-8) |
| **A firewall** | The devices reach these services and nothing else: no routing to the internet, or to the plant's own network |

**The devices need** IPv4 over Ethernet or Wi-Fi, about 50 KB of RAM for the client and 13 KB for the network
stack ([memory.md](memory.md)). A device on Modbus or a serial line fits neither design as it is: a program on the
Linux device speaks for it, through the forwarder as today.

**If the Linux device fails, the site is offline.** Both designs can have a second one that takes over the site's address (VRRP). For A that is easy, as
a relay keeps nothing: the devices just connect again. For B see [site-gateway.md](site-gateway.md), section 8.

## 3. Design A: the relay

```mermaid
flowchart LR
    D[FreeRTOS device] -->|"mutual TLS, from end to end"| R
    subgraph Linux device
        R[TCP relay]
        F[Client and forwarder]
    end
    R -->|the same bytes| B[(Cloud's broker)]
    F -->|its own mutual TLS| B
```

### 3.1 The parts

- **The relay** is a ready-made program, such as HAProxy or nginx in TCP mode. It has one destination, the cloud, in its
  own configuration. It must never be a general proxy.
- **The devices keep the cloud's host name.** The site's DNS answers it with the Linux device's address. SNI and the
  certificate check work as before, because the client checks the name and not the address (TLS-4, TLS-5).
- **The relay must look up the real address elsewhere,** or it connects to itself.
- **Its idle timeout must be longer than 1.5 keep-alives:** over 450 s with the default of 300 s, over 30 minutes with the longest,
  1,200 s. With a timeout of 3 s, a device connected 5 times in 15 s, without end. nginx's default is
  [10 minutes](https://nginx.org/en/docs/stream/ngx_stream_proxy_module.html), so it fits the first and not the second.
- **Limits:** connections for each local address, and in all, so that one faulty device can't use them up.

### 3.2 What it needs from us

| Where | What |
|---|---|
| Client, contract, back end | Nothing |
| Client's documents and tests | Done: [relay-guide.md](relay-guide.md), with its files in `app/site/` and a system test |
| Linux device's application | The relay's state in its health report. Otherwise "the site is down" looks like 30 broken devices |
| Cloud | Should know which devices share a site, for alarms. A note in its device database is enough |

The gateway shares its places and handshakes by address, and its
[tests](https://github.com/mmikki/lean-iot-gateway/blob/main/docs/device-port.md) have 20 devices behind one. A whole site is
one address there: during an attack from many addresses, its devices wait for one turn after another.

### 3.3 Its weak points

- **An outage loses readings.** The client keeps 4 unacknowledged messages by default, and none across a restart. In a 20 s outage
  the reference firmware took no readings at all: 11 in 30 s, where B delivered 30. A product can store its own,
  in each device and in its flash.
- **The site sees nothing.** Whoever must inspect what leaves the plant can't, and may forbid the design for that reason.
- **The cloud must accept what the oldest device can do,** in TLS versions, algorithms and keys, on a port that is open
  to the internet, for as long as that device lives.

### 3.4 A with an outer tunnel

The relay can send the devices' connections through an encrypted tunnel of its own, such as WireGuard, to a private
address in the cloud. The devices' port is then not on the internet at all, and the outer layer has the Linux
device's stronger security, while each device is still met from end to end.

This protects the cloud **without** making the Linux device a trusted middle. **It was tried with WireGuard,** and HAProxy at both ends:

| Tried | Result |
|---|---|
| Unchanged firmware: registration, configuration, telemetry | Works |
| What the link carries | Only the tunnel's packets, beside those that find neighbours. Nothing could connect to the devices' port from outside the tunnel |
| The link cut for 8 s | The device's connection survived. 5 readings were lost: the client keeps 4, and refused the rest (`IOTC_E_FULL`), as in A without a tunnel |
| Its cost in bytes | About 30% more to connect, and 70% more for a small message (section 6.3) |

**What to know before using it:**

- **It needs the right time.** WireGuard uses the system's clock as a counter that must only go up, and
  [a clock that jumps back stops it](https://www.wireguard.com/known-limitations/). So a Linux device without a battery for its clock can be locked out after a power cut, until its time is
  right. It must get the time outside the tunnel.
- **Its keys are plain keys,** without certificates and not in the TPM. The cloud keeps a list of the Linux devices' public keys, and removes one to shut it out.
- **It needs a packet every 25 s or so** behind a mobile network's address translation, or a command waits until the site speaks:
  [the usual setting](https://www.wireguard.com/quickstart/). That is about 6 MB a month for the site (calculated).
- **The tunnel's end in the cloud** is one more thing to run, twice if it mustn't fail. It passes the connections to the broker unread.
- **On AWS** the broker can have a private address, through a
  [VPC endpoint](https://docs.aws.amazon.com/iot/latest/developerguide/IoTCore-VPC.html). Not tried.

**The alternative is mutual TLS between the two relays:** ordinary TCP on port 443, certificates, and perhaps a key in the TPM. It wasn't tried. It suits networks that let no UDP through.

## 4. Design B: the tunnel

```mermaid
flowchart LR
    D[FreeRTOS device] -->|"mutual TLS"| M
    subgraph Linux device
        M[(Local broker)] <--> F[Forwarder and client]
    end
    F -->|"one mutual TLS connection"| B[(Cloud's broker)]
    B <--> U[Site service]
    U <--> E[Back end]
```

### 4.1 The namespaces decide what it is

The forwarder has one namespace for each direction on each side, set only by the integrator (FWD-7, FWD-26). They
are easy to overlook, and they make two different systems:

| | **Data only** (the default) | **The tunnel** |
|---|---|---|
| `local_up`, `local_down` | `cloud/out/`, `cloud/in/` | `d2c/`, `c2d/` |
| The devices' firmware | Another one: no registration module, other topics | Unchanged |
| Registration, configuration, health, maintenance, updates | None for each device | All, for each device |
| The cloud sees | The Linux device's data | Each device, below the Linux device |
| **Where trust ends** | What the devices choose to publish there | **Every topic of every device** |

The last row is the price. The namespaces are the boundary of what may leave and enter (FWD-27). In the tunnel, whoever
speaks for the cloud can reach every topic of every device at the site, and the broker's access rules are all that keeps the devices
apart.

A device's topic is carried whole, below the Linux device's own namespace:

```text
device        d2c/SN-0001/register
in the cloud  d2c/GW-0001/fwd/SN-0001/register

in the cloud  c2d/GW-0001/fwd/SN-0001/register/ack
device        c2d/SN-0001/register/ack
```

So the cloud's broker needs no new rule: the Linux device can't write outside its own namespace, nor speak for another site.

**What follows from it:**

- **One pair only.** With `d2c/` as the local namespace, programs that publish under `cloud/out/` are no longer forwarded. The
  Linux device's own topic forwarding and the tunnel are in each other's way. Without a change, such programs can publish under
  `d2c/local/...`, a name that no device may have. Better: let the forwarder have several pairs.
- **AWS allows [7 slashes](https://docs.aws.amazon.com/general/latest/gr/iot-core.html) in a topic.** The longest one,
  `c2d/GW-0001/fwd/SN-0001/fw/1.3.0/B/65536`, has exactly 7. Nothing can be added.
- **The rules come from the cloud** (FWD-31). A wrong set cuts off every device at the site. The Linux device itself stays
  reachable, so it can be undone.

### 4.2 The local broker

- **Mutual TLS with the devices' IDevIDs,** and rules that tie each to its own topics, as
  [cloud-guide.md](cloud-guide.md), section 2, asks of a cloud. Mosquitto reads only the common name, so that must be the serial number.
- **Limited until released** must be enforced here too, or a held device goes on talking to the site.
- **Its limits are the site's:** queue, persistence and largest packet (forwarder guide, section 4).

### 4.3 The local broker's certificate

A's devices meet the cloud's certificate, as always. In B they meet the Linux device's. They check its name and CA, and can't turn that off (TLS-4), so it needs a certificate that they trust.

| Way | For | Against |
|---|---|---|
| **The Linux device's own IDevID** (the owner's idea). The vendor allows it to act as a server, and the devices trust the vendor's gateways | Nothing to issue, renew or run. Doesn't expire in an outage. The key can't leave the TPM | The vendor must issue it so from the start. The devices check no revocation (TLS-11), so a list must shut one out |
| **The cloud signs one for the site** | Can be renewed and refused from the cloud. Works between vendors | A new service with a CA. It must outlive the longest outage, or the site stops when it expires |
| **One certificate for all sites** | The devices need no setting for each site | Any Linux device of ours can pose as the broker of any other site |

**Suggested: the first.** It was tried, and works with today's firmware, if the certificate has a DNS name, allows use as a server, and comes from a CA for gateways only. The devices must not trust the vendor's root: a sensor's own
certificate could then serve as a gateway's.

**It needs a list of who belongs together.** Every gateway of the vendor is genuine, and anybody can buy one. So each site has a *pack list* of serial numbers, set by the cloud or approved by a technician on site: the Linux device admits only these
devices, and the devices accept only these gateways. A device can hold several gateways' names (TLS-12), given at its start. The client's reconciled domains with local edits fit such a list. Good IDevIDs and this list answer who may talk to
whom with little to run. [site-gateway.md](site-gateway.md), sections 6.1 to 6.3, has the design and what it doesn't cover.

### 4.4 Management must pass the backlog

**Found by trying.** Registration, configuration and firmware pieces are QoS 0, which is right on a direct connection, as the
sender asks again. The forwarder drops QoS 0 while its window is full (FWD-16), which is right for telemetry. Together: with another device's
1,000 waiting messages, a device tried to register 6 times in 45 s, and none reached the cloud.

After a real outage the backlog can take hours, and in that time no device can register, be configured, held, or updated.
A device that restarts then sends nothing, because its gate is shut until it is answered (REG-8). **Management is lost exactly when it
is needed.**

**The answer, also tried: keep telemetry out of the forwarder's rules.** A small program beside it, the store, writes readings to disk, sends them in
batches through the same forwarder, and deletes them when the cloud says it has them. The forwarder's window never fills, so management passes: a new device registered in 0.2 s while 5,000 readings
drained. It also makes use of a large disk, and one day's backlog drains in minutes instead of hours (calculated). [site-gateway.md](site-gateway.md), section 5, has the design.

Priorities in the forwarder itself ([api-design.md](api-design.md), 54.5) are then no longer a condition for B. Large sites with today's forwarding may still want them.

### 4.5 One connection, one set of limits

The cloud sees one device, and limits it as one:

| Limit | What it means for a site |
|---|---|
| Window ÷ round trip (forwarder guide, section 5) | 16 messages at 300 ms: about 50 QoS 1 messages a second for all |
| The client's publish limit (MQTT-12) | One for all. The devices' registrations and reports count too, unlike the Linux device's own |
| AWS IoT Core: [100 publishes a second](https://docs.aws.amazon.com/general/latest/gr/iot-core.html) on a connection, both ways together, and the rest is discarded | A firmware download takes about 40 of them: 20 questions and 20 answers. So at most two devices at a time |
| lean-iot-gateway holds a device that floods | One crazy device gets **the whole site** held, unless the local broker stops it first |

### 4.6 What the cloud must add

A **site service** takes the site's prefix off and puts it on. The back end behind it works as before. It is small, but
it is where the cloud's trust is decided, so it must:

1. **Know which devices belong to which site,** from its own database, never from the message. Azure does the same: a device's
   [parent is declared in the cloud](https://learn.microsoft.com/en-us/azure/iot-edge/iot-edge-as-gateway).
2. **Enforce held and released again.** The cloud's broker can't: it knows only the Linux device.
3. **Keep the path with each message,** direct or through which site, and raise an alarm for a device that appears on two.
4. **Limit each device,** as the broker does for a direct one.
5. **Expect old messages.** Hours of them can come after an outage, in which a device has restarted or moved.

### 4.7 What it needs from us

| | Where | What | Without it |
|---|---|---|---|
| **1** | Beside the forwarder | The store, and the format of its batches (4.4) | Not safe to run |
| **2** | Cloud guide, demo, gateway's documents | The site service's duties, and a reference (4.6) | The cloud believes whatever the Linux device says |
| **3** | Linux device | A site program: keeps the pack list as a reconciled domain (4.3), writes the broker's rules from it, and reports what it sees (5.2) | The cloud can neither see nor control the local broker |
| 4 | Forwarder | Several pairs of namespaces (4.1) | A workaround |
| 5 | Client's tests | The firmware through the tunnel, with outages and restarts | |

## 5. Security

### 5.1 Neither is safer as such

The Linux device can be the stronger guard. It has a TPM, frequent updates, and room for new algorithms. The UK's NCSC, with CISA and
others, advises for operational technology to put
["up-to-date, security-hardened components"](https://www.ncsc.gov.uk/files/ncsc-secure-connectivity-for-operational-technology.pdf)
between obsolete devices and external systems, and names a protocol gateway as an example. That is B.

The same document gives the price: a control that handles decrypted traffic
"is in a position of significant trust", and if it is compromised, so is what it protects. So **B moves the risk to one place. That is a gain only if that
place is really better kept than the devices,** for the site's whole life, and by somebody whose task it is.

**How weak are our FreeRTOS devices?** Today, not very: the same Mbed TLS as on Linux, the same algorithms, and signed updates.
What may weaken them: a build with TLS 1.2 only, to save flash; a key in software where there is no secure element, as in our own reference board;
rare updates; and later, algorithms too large for them, such as post-quantum certificates. The case for B grows with the devices' age.

### 5.2 Each interface: who proves what, who decides, and what the cloud sees

| Interface | | A | B |
|---|---|---|---|
| **Device ↔ next hop** | Proves | The device to the cloud, and the cloud to the device | The device to the local broker, and the broker to the device |
| | Decides what it may do | The cloud's broker | The local broker, by rules that must come from the cloud |
| **Linux device ↔ cloud** | Proves | Itself only. For the devices it is a wire | Itself, **and it vouches for the rest** |
| | Decides | Nothing for the devices | The cloud's broker: only its own namespace. Then the site service |
| **Local programs ↔ local broker** | | Not in the devices' way | **On the same broker as the devices.** Its rules keep them apart |
| **People at the Linux device** | | Can stop the site | Can read, change and send everything there |
| **The cloud sees** | A device's identity | Proven to it | Told by the Linux device |
| | Refused and unknown devices | Yes | Only what the site program reports |
| | TLS version, address, moments of connection | Yes | Only what the site program reports |
| | Attempts inside the site | No | Can be reported |
| **The cloud controls** | Hold, release, shut out | At once, at its own broker | At once for what reaches the cloud. At the site, only once the Linux device takes it |
| | While the site is offline | The device is offline too | **The last rules go on,** also for a device that should be held |

**So B needs three rules:**

- **Everything is checked twice:** at the local broker, and again in the cloud. Neither relies on the other.
- **The cloud decides, the site carries out.** The list of devices and their states is a reconciled domain, so the cloud knows what
  the site really has. A device that isn't on it is refused.
- **What the cloud can't see, it must be told:** devices refused and unknown, connections, the rules and the certificate in use, and the
  Linux device's own software. It is a report from a device, and so not proof.

### 5.3 If a part is broken into

| Broken | A | A with an outer tunnel | B |
|---|---|---|---|
| **A device's key is copied** | Works from anywhere on the internet, until the cloud shuts it out | Only from inside a site | **Only from inside its site.** The cloud needn't accept the devices' CA at its door at all |
| **A device is taken over** | Speaks for itself, to the cloud | The same | Speaks for itself, to the local broker. A flood harms the site first |
| **The Linux device is taken over** | Can stop the devices, not read or imitate them | The same | **Reads and invents all data, and sends any command or setting.** It can't install foreign firmware: the device checks the signature itself |
| **Someone in the site's network** | Can block, and attack the devices' TLS | The same | Can also attack the local broker |
| **A fault in the devices' TLS** | Can be used from the internet, by whoever is on the way to the cloud | From the site only | From the site only |
| **A fault in the Linux device's exposed software** | A relay reads no content: little to attack | The same, and the tunnel | A broker and its TLS. More to attack, and more to win |
| **The cloud is taken over** | Commands every device | The same | The same, but the site can refuse: a limit on commands, or a local lock |

**What reduces B's worst row:** commands that act on the world are signed in the cloud and checked in the device, so that the Linux device can delay but not invent them. A signature alone isn't enough: the Linux device also gives the site its
time, so it could keep a genuine command and deliver it an hour later. [site-gateway.md](site-gateway.md), section 7, has a way in two steps that needs no clock. Until a site has it, ask: *what is the worst a forged command
can do here?*

### 5.4 What protects the cloud

| Threat | A | A with an outer tunnel | B |
|---|---|---|---|
| Old TLS and weak keys at the cloud's door | It must accept them | Behind the tunnel | Not accepted |
| Identities accepted from the internet | All devices | The Linux devices | The Linux devices |
| A site's devices flood | The cloud limits each | The same | The local broker can stop it before the modem |
| Wrong or hostile content | The cloud checks | The same | Can be checked at the site too, against the schemas. The cloud must still check |

## 6. Compared

### 6.1 For the operation

| | A | B |
|---|---|---|
| **Outage of the link** | Readings are lost beyond a few messages, unless each device stores them | The broker keeps them, up to its queue. Nothing was lost in 20 s |
| **A device restarts in an outage** | Offline until the link is back | Connected to the site, but silent: not registered. Once the link is back it asks again within 5 minutes |
| **A message is acknowledged when** | The cloud has it | **The site has it.** Messages past the broker's limits are lost, and nobody is told (forwarder guide, section 4) |
| **Local use without the cloud** | None: the device has one connection, and it goes to the cloud | Possible: a display or a control on the site's broker |
| **One device's fault** | Its own | Can hold up the site (4.5) |
| **Finding a fault** | Each connection is seen in the cloud | Two more places to look: broker and forwarder |
| **The Linux device is updated** | All reconnect. Ten devices did so within 2 s, with short test delays | The same, and with TLS to the local broker only |
| **New parts to run** | A relay | A broker, a store, a site program, a site service |

### 6.2 For the cloud's load

For 1,000 sites with 50 devices each. **Calculated,** but for the time of a connection, which the gateway's documents have as measured:

| | A | B |
|---|---|---|
| Connections | 51,000 | 1,000 |
| All connect again: processor time, at 1.3 ms each | 66 s | 1.3 s |
| The same at the gateway's default, 300 a second for each core | 170 s on one core | 3 s |
| AWS, connections, at [$0.08 for a million minutes](https://aws.amazon.com/iot-core/pricing/) | $179 a month | $3.50 a month |
| Messages, registrations, reports, storage | The same | **The same,** and the site service's work |

**B's gain is real where connections are the limit:** quotas, the return after an outage, open files. It is small in money, 18 cents a month for a site,
and none in the back end's work.

### 6.3 For the modem

**Measured** as whole packets, with Ethernet, IP and TCP, both ways:

| | A | A in WireGuard | B |
|---|---|---|---|
| Ten devices connect | 62 KB | 81 KB | 2.4 KB: their registrations only |
| One small QoS 1 message | 294 bytes in 3 packets | 495 bytes in 3 packets | 260 bytes in 2.2 packets |

- **B is the smallest for each message,** although its topics are longer: its messages share packets, as they share a connection. In batches it needs less still.
- **Idle,** at a keep-alive of 300 s, each cloud connection costs about 1.6 MB a month: one for each device in A, one for the site in B.
- **The outer tunnel costs the most,** in proportion, for small messages. For large ones it hardly matters.

## 7. Which, and when

| If the site | Then |
|---|---|
| has devices kept up to date, and mostly good coverage | **A** |
| has commands that could do harm if they were forged | **A,** or B with signed commands. Signed commands are worth having in A too, against a cloud that is broken into |
| has a Linux device that nobody maintains | **A.** B makes it the weakest point |
| mustn't show the cloud's port to the internet, or its devices' TLS is ageing | **A with an outer tunnel** |
| must inspect what crosses its border | **B** |
| must lose no readings in an outage of hours | **B,** or A with storage in each device |
| goes on working locally without the cloud | **B** |
| belongs to a cloud where connections are the limit | **B** |
| has devices too small for our client, or without IP | The forwarder as today: data only |

**One site can have both:** a relay for the devices that must be met from end to end, and the broker for the rest. A device has one connection,
so it is one or the other for each device.

**Suggested order:**

1. ~~**A in an outer tunnel:** a guide with a tried configuration, and a system test.~~ Done: [relay-guide.md](relay-guide.md). It is useful at once, and names, time and firewall are the same for B.
2. ~~**The contract for B on paper:** the topics of 4.1, the store's batches and their answer, and the pack list as a domain.~~ Done: [site-contract.md](site-contract.md), a draft until the store is built.
3. **A simple reference of B** in lean-iot-cloud-demo, first without the store, which is done, then with it. [site-gateway.md](site-gateway.md), section 13, says what is in it and what isn't.
4. **Signed commands,** then a second gateway: each by itself, when it is wanted.

### 7.1 Across the repositories

| Repository | A | B |
|---|---|---|
| lean-c-iot-client | Guide, test, a health section | Contract, cloud guide, tests. Later: several namespaces in the forwarder, signed commands in the reference firmware |
| lean-iot-cloud-demo | Nothing | The reference: a site with its store, a site service, and the duties |
| lean-iot-gateway | Nothing | A kind with higher limits for sites. Message expiry (its M12), for old commands |
| tiny-test-harness | Perhaps a relay | Nothing known |

- **If only one side is updated:** in A nothing depends on it. In B a cloud without the site service gets topics below `fwd/` that it doesn't know, and the
  devices stay unregistered and silent. That is safe, but looks like a fault.
- **If something fails in the middle:** section 6.1. In B, the site program must report a forwarder that stands still.
- **Can it be undone from afar?** The move between A and B is two settings in each device, its server and its CA, and a wrong one cuts the device off for good.
  **So it may not be a remote setting** without a trial and a way back, as the `mqtt` domain has (RCN-22). Until there is one, it is done on site or with a signed update,
  which has its own way back. The site's DNS could choose instead, as in our tests, but only if the local broker's certificate has the cloud's name.
  Then that broker can pose as the cloud, and A has lost what it is chosen for. Don't.

## 8. What was tried

On 2026-12-29 with release 0.8.0, in a copy of the repository: the reference firmware in QEMU, `iotc-ref` as the Linux device, Mosquitto on both sides, HAProxy 3.0 as the
relay. These tests aren't in the repository. The relay in WireGuard has one there since (`test_relay.py`).

| Tried | Result |
|---|---|
| Unchanged firmware through the tunnel: registration, configuration, telemetry, a command | Works |
| A signed update of 215 KB in 421 pieces | Works both ways, 5.1 s each, without a mobile network's delay |
| An outage of 20 s, with a reading a second | In 30 s: A 11 readings, B 30 |
| A restart during an outage, in B | Connected to the site in 4.5 s, not registered. Registered 6 and 13 s after the link was back, with the first resend after 1 s instead of 10 |
| Registering while 1,000 messages of another device drain at 10 a second | **None of 6 attempts arrived in 45 s** |
| Ten devices through HAProxy, which is then restarted | All connected again |
| HAProxy with an idle timeout of 3 s | 5 connections in 15 s |
| A in WireGuard: the firmware, ten devices, a cut link | Section 3.4 |
| The Linux device's IDevID as the local broker's certificate, and a list of approved devices | Works. A genuine gateway with another name is refused, and so is a certificate for clients only |
| B with a store beside the forwarder, and with a second Linux device that takes over | [site-gateway.md](site-gateway.md), section 12 |

**Not tried:** real hardware, a mobile network, AWS IoT Core, EMQX as the local broker, more than ten devices, an outage of hours, and the local broker's key in a TPM.

## 9. The owner's answers, and what is left

**Answered on 2026-12-29:**

| Question | Answer | What it led to |
|---|---|---|
| How long must readings survive? | As long as an expensive Linux device can hold them | The store on disk (4.4) |
| What about forged commands? | Some integrators, such as electricity utilities, will surely want signed commands | Commands in two steps, as a design |
| What if the Linux device fails? | An integrator may want a hot spare | Two gateways that share nothing, with VRRP |
| Is the outer tunnel worth trying? | Yes, probably first | Tried (3.4), and now the first step |
| How does the local broker get its certificate? | The Linux device's IDevID may allow use as a server. With a list of approved serial numbers, set by the cloud or a technician, that is strong without much complexity | The suggested way (4.3), tried |
| Shall a device accept more than one gateway's name? | Yes. A hot spare needs it, and so does changing a broken gateway without a visit to each device | Built (TLS-12; [api-design.md](api-design.md), section 56) |
| Is B worth it? | It is complex in full. A good architecture draft helps integrators, and a simpler reference shows that it works. Its scope is about right | [site-gateway.md](site-gateway.md), section 13 |

**Left to decide:** shall signed commands come sooner? They are useful in A and B alike, and nobody can add them to devices that can't be updated.
