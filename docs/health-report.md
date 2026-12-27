# The health report

What a device tells the cloud about itself, so that operations see a
problem in the field before a customer does: what is in the report, when
it is sent, what it costs, and why it was decided so.

**Status:** decided by the owner on 2026-12-27, and built except for the
connection's and the modem's parts (`link`, `cellular`). The contract
is here: [health.schema.json](../api/schemas/health.schema.json), in
[asyncapi.yaml](../api/asyncapi.yaml), and the requirements HLT-1 to HLT-9
([requirements.md](requirements.md), section 4.13). **No release has it
yet:** section 9 says what is next. A cloud should allow it already
now ([cloud-guide.md](cloud-guide.md), sections 2 and 5).

It is for three readers: the integrator, who gives the application's and
the modem's part (sections 2 to 5); the cloud's builder (section 4, and the
cloud guide); and whoever wants to change a decision (section 8).

## 1. In short

| Question | Decided |
|---|---|
| Format | JSON. Each field has a fixed number too, so that CBOR can follow |
| When | Every hour, and at once when a problem begins or ends |
| Topic | `d2c/{serial}/health`, QoS 1, also while the device is held |
| Every application gives | Its work expected and done, and its problems now |
| Every device tells of its connection | `link`, the same for each kind, and `cellular` if it has a modem |
| Keep-alive | 300 s in the reference applications, no longer 60 s |

## 2. What is reported

Each number answers a question that somebody acts on. The rest stays out.

```json
{
  "v": 1, "uptime_s": 864000, "interval_s": 3600,
  "client": {
    "connects": 4, "connect_failures": 1, "ended": {"resolve": 1, "ping_timeout": 2}, "connected_s": 863120,
    "published": 14402, "not_published": 2, "received": 37, "dropped": 0, "gated": 0,
    "rtt_min_ms": 95, "rtt_max_ms": 2310, "ack_max_ms": 2840, "longest_step_us": 1800
  },
  "platform": {"free_memory_min": 41200},
  "app": {"expected": 14400, "done": 14393},
  "problems": [{"code": "sensor_read", "since_s": 5400, "count": 118}],
  "link": {"type": "cellular", "downs": 3, "down_s": 512, "segments": 31200, "resent": 1870},
  "cellular": {
    "tech": "lte_m", "tech_s": {"lte_m": 861200, "gsm": 2288}, "operator": "24405", "roaming": false, "band": 20,
    "rsrp_dbm": -84, "rsrq_db": -17, "sinr_db": -2, "sinr_min_db": -6,
    "registrations_lost": 1, "rejects": {"15": 2},
    "pdp_drops": 2, "pdp_failures": 0, "pdp_causes": {"36": 2}, "pdp_address": "private",
    "cell_changes": 57, "modem_resets": 0, "tx_kb": 3710, "rx_kb": 940,
    "last_loss": {"layer": "pdp", "cause": 36, "lasted_s": 86400, "down_s": 190, "rsrp_dbm": -86, "sinr_db": -5}
  }
}
```

The schema says what each field means. This is who writes them, and why:

| Part | Written by | What it is for |
|---|---|---|
| `client` | The client | Is the connection stable, why does it end, do messages get lost, is the network or the cloud slow, does something block the loop? |
| `platform` | The platform layer, what it knows | Does memory leak, is the battery low, does the flash wear out? |
| `app` | **Every application** | Does the device do its job? |
| `problems` | The client and the application | What is wrong at this moment, and for how long? |
| `link` | The platform layer | What is it connected with, and how well does that work? |
| `cellular`, `wifi` | The modem's or the Wi-Fi's driver | Why does the wireless connection fail? (section 3) |
| Any other name | The application | The product's own numbers, with a schema of its own, as in the registration (REG-10) |

**`app` is the most important part.** `expected` is how much work the
application should have done by now, and `done` how much it did, in units
the product defines: readings, deliveries, cycles. Only the application
knows. It finds the worst failure: **the client answers pings while the
application is dead.** The connection looks healthy, and `done` stands
still. Don't compare it with `client.published`, which counts the
client's own messages too.

**`problems` says what is wrong now.** A counter may show a stall only
once it has ended ([cloud-interop.md](cloud-interop.md), question 5; issue
#14), and it may last for hours. Each problem has a short, fixed code, such
as the client's own `fwd_stall`. One that ended before anyone was told stays
in the list, with `ended_s`, how long ago it ended, until a report with it has
arrived. So a fault that comes and goes shows too.

**Rules for the numbers:**

- **Counters run from the device's start.** A lost report loses nothing:
  the next says it all, and the cloud takes the difference. A smaller
  `uptime_s` than before means that the device restarted.
- **Peaks** (`rtt_min_ms`, `rtt_max_ms`, `ack_max_ms`, `longest_step_us`,
  `sinr_min_db`) run from the last acknowledged report. From the start, one
  old peak would hide every new one.
- **What isn't known is left out.** 0 means none.
- **At most 1,200 bytes,** without spaces. It fits in one packet, also on a
  mobile network, and is one message in every cloud's price list.
- **Fields are added, never changed.** Whoever reads ignores what they
  don't know.
- **A field's number is its own for ever.** The checks refuse a number used
  twice (`api/check_api.py`).
- **Nothing about people or places** (section 3), no secrets, no logs.
  Versions and the reason for the last start are in the registration.

## 3. The connection, and the modem

In many IoT systems the wireless connection is the most common trouble,
and the easiest to misjudge: everything looks like "the device is
offline". So the report tells **which layer failed**:

```
radio ──▶ network ──▶ PDP context ──▶ TCP and TLS ──▶ MQTT ──▶ application
strength,  registration, data           resent,          keep-alive  work done
noise      roaming       connection     round trip
```

The first three only a modem has: they are `cellular`. "PDP context" is
2G's and 3G's name, and covers 4G's PDN connection.

**A strong signal isn't a good one.** The example shows it: -84 dBm is
strong, but a `sinr_db` of -2 means that noise and interference are
stronger than the signal. A dashboard with dBm alone calls this device
healthy. So with `rsrp_dbm`, give `sinr_db` too if the modem knows it.
[LwM2M's object 4](https://github.com/OpenMobileAlliance/lwm2m-registry/blob/prod/4.xml)
also keeps the two apart.

**A device can't report while it is offline.** So `last_loss` keeps the
moment, and the next report tells what happened. Meanwhile only the cloud
can notice.

**What the pattern probably means.** From general knowledge, not yet tried
with a real modem: a pilot should correct it.

| Seen | Probably | What helps |
|---|---|---|
| `rsrp_dbm` low | Bad coverage | Another place, or a better antenna |
| **`rsrp_dbm` good, `sinr_db` low** | **Noise or interference,** perhaps from the product's own power supply, or several cells equally strong | The antenna's place, shielding, another band. Not a stronger antenna |
| Signal good, `rejects` rise | The SIM: no contract, blocked, no roaming | The operator, with the cause |
| Signal good, `pdp_failures` rise | A wrong access point name (cause 27), or the contract | The settings |
| `pdp_drops` rise, `lasted_s` always the same | The operator ends each connection after that time | Nothing is broken. Reconnect, but not the whole fleet at once |
| None of these, but `ended.ping_timeout` rises | Something on the way forgets silent connections | A shorter keep-alive (section 7) |
| `rtt_max_ms` high, `tech_s.gsm` grows | Fallen back to 2G | Coverage, or the modem's settings |
| `resent` high, signal good | A full cell, or a bad path behind it | Compare with others at the same operator |
| `ack_max_ms` high, `rtt_max_ms` not | **The cloud** is slow | Not the device |
| `tx_kb` far above what MQTT sent | Something else uses the SIM (section 7 has one such thing) | Find it before the bill does |
| `modem_resets` rise | The modem's firmware, or its power supply | The modem's maker |

**A mixed fleet:**

- **A part is there if the hardware is.** No `cellular`: no modem.
- **`link.type` is what is used now.** A device on Ethernet with a modem in
  reserve sends `cellular` too, so a dead reserve shows before it is needed.
- **Compare like with like:** by `link.type` first, then by `tech` and
  `operator`. A round trip of 2 s is normal with NB-IoT, and a fault on
  Ethernet.
- `wifi` has its own signal and noise. Ethernet needs only `link`.

**For the modem's driver:**

- **Read the values while the radio is on anyway.** Never wake it only to
  measure. Many modems know the SINR only while connected.
- **Never block.** An AT command can take seconds, and the client's loop
  doesn't wait (EVT-2). The driver keeps the last values, and the report
  takes those.
- **Write down, for each modem model, which command gives which field.**
  Makers mean different things by the same name.

**What stays out:** the cell's number, as it tells where the device is, and
perhaps where a person lives; its field number, 23, is kept free. A product
that needs it adds it in a section of its own, after deciding about that.
Also the numbers of the SIM and the modem (ICCID, IMSI, IMEI) and any
address. The modem's model and firmware belong in the registration: a bad
modem firmware shows only when one compares by it.

## 4. When it is sent

1. **Every hour** by default. The cloud can set 5 minutes to 24 hours for
   each device, in a configuration domain `health`.
2. **Not to the second.** It takes the place of the ping nearest to its time,
   up to half a keep-alive early or late, or follows the next message once it
   is due. So it doesn't wake a radio for itself alone. (Only later would
   save nothing: on a quiet device the ping goes just before.)
3. **At once when a problem begins or ends,** but not within 5 minutes of
   the last report. That wait doubles with each such report in a row, up to
   the interval: a loose contact would otherwise cost 288 reports a day.
4. **After a restart,** within a random minute of the registration's
   answer, `stored` or `hold`. So does one that fell due while there was no
   connection: after an outage the whole fleet comes back at once. Otherwise
   a reconnection sends none.
5. **At QoS 1.** The client pings when it has sent nothing, *or received
   nothing*, for a keep-alive (CONN-2). So only a message that is answered
   replaces a ping. The PUBACK also tells from when to count the peaks.
6. **After the device's own data.** Without room it waits, and only the
   newest is sent.
7. **Without a PUBACK it isn't sent again.** The next report says it all, 5
   minutes later, then after twice as long each time, up to a day. A server
   that ends the connection at each report would otherwise keep the device
   from ever staying connected.

**Silence says something too.** A device that is connected but has sent
no report for two intervals and a keep-alive is broken inside.

## 5. The API

An optional module, attached like registration (`iotc/iotc_health.h`, library
`iotc_health`). Without it, a product pays nothing:

```c
static iotc_health_t health;

/* If it has numbers of its own: sections, as the registration's (REG-10) */
iotc_health_config_t cfg = { .sections = my_sections, .n_sections = 1, .interval_s = 0 };   /* 0: 3600 */
iotc_health_init(&health, &client, &cfg);           /* after iotc_init(), before the configuration model */

/* Every application, from any task: */
iotc_health_work(&health, 1, ok ? 1 : 0);           /* expected and done: added to both */
iotc_health_problem(&health, "sensor_read", !ok);   /* begins, or ends */

/* With the reconciled configuration, one more domain in the application's list
 * (iotc/iotc_health_recon.h, library iotc_health_recon): the cloud sets the interval */
domains[n++] = iotc_health_recon_domain(&health);

/* The platform layer, beside pal_device_info(); FreeRTOS's gives the least free memory: */
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w);
```

- **Count the expected work where it can't hang with the work,** such as from
  a timer. Otherwise neither number moves when the application dies, and the
  failure looks like a rest.
- **Without `iotc_health_work()` the report has no `app`,** so the cloud sees
  that the application gives none.
- **A code must be a constant:** only its address is kept. At most eight
  problems at the same time.
- **The module takes the peaks** (`iotc_peaks_take()`): the application doesn't.

**Planned,** for the modem's driver, when it has new values. The design in
[api-design.md](api-design.md), section 49, replaces this sketch:

```c
iotc_health_cellular_t now = IOTC_HEALTH_CELLULAR_UNKNOWN;                     /* every field: not known */
void iotc_health_cellular(iotc_health_t *h, const iotc_health_cellular_t *now);
void iotc_health_link_lost(iotc_health_t *h, iotc_health_layer_t layer, uint8_t cause);
```

- **The client decides when, the others only what.** So the timing, the
  cost and passing a hold are right in every product.
- **Any task may call `iotc_health_work()` and `iotc_health_problem()`:** they
  only store numbers.
- **The modem's values are a structure, not free text,** so names and units
  are the same in every product. The module keeps the minimum and the time
  with each technology.
- **It takes 3.9 KB of flash and 1.5 KB of RAM** on a Cortex-M4, 1,200 B of
  the RAM for the report itself (`scripts/size.sh tls12+health`), and 0.4 KB
  of flash more in the client. In a product without registration, the JSON
  writer adds 0.8 KB.

## 6. What it costs

Measured on 2026-12-27 between `iotc-ref` 0.6.0 and an MQTT server, with
MQTT 5, TLS 1.3 and IPv4: all bytes of the three packets of an exchange,
the message, its answer, and TCP's acknowledgement of that. The ping is
measured. The reports are calculated, by a formula that gives exactly what
was measured for a ping, a small message (215 bytes) and a registration of
298 bytes.

| Bytes | Ping | Report on Ethernet: CBOR | JSON | With a modem: CBOR | JSON |
|---|---|---|---|---|---|
| The report | 0 | 112 | 510 | 203 | 959 |
| MQTT | 4 | 32 | 32 | 32 | 32 |
| TLS | 57 | 47 | 49 | 52 | 48 |
| TCP | 60 | 60 | 60 | 60 | 60 |
| IP | 60 | 60 | 60 | 60 | 60 |
| **Together** | **181** | **311** | **711** | **407** | **1,159** |

CBOR here has numbers for the names. With the names it saves only about
20%. TCP timestamps, as on Linux, add 12 bytes a packet, and IPv6 20. The
Ethernet report here is the example above without its modem.

**A month, for a device with a modem that sends nothing else,** with a
keep-alive of 300 s, pings included:

| Report | CBOR | JSON |
|---|---|---|
| None | 1.56 MB | 1.56 MB |
| **Every hour** | 1.73 MB | **2.27 MB** |
| Every 15 minutes | 2.21 MB | 4.38 MB |
| Every 300 s, in place of every ping | 3.52 MB | 10.01 MB |

At $0.03 per MB, [one operator's list price](https://www.hologram.io/pricing/),
the hourly report as JSON is about 2 cents a month for each device, and
CBOR would save 1.6 of them.

**What the clouds charge:** AWS IoT Core
[doesn't charge for pings](https://aws.amazon.com/iot-core/pricing/additional-details/),
and neither does
[Azure IoT Hub](https://learn.microsoft.com/en-us/azure/iot-hub/iot-hub-devguide-pricing).
Each report is a message with a price, the same for JSON and CBOR: AWS
counts in 5 KB, Azure in 4 KB.

**On a battery,** not measured: the network keeps the radio on for a while
after each exchange, [over a minute](https://developer.nordicsemi.com/nRF_Connect_SDK/doc/2.2.99-dev3/nrf/app_power_opt.html)
in some. So what counts is how often the radio wakes, not how many bytes
it sends.

## 7. The keep-alive

It decides more about the cost than anything in the report. For the same
device, pings alone: 7.8 MB a month with 60 s, 1.6 MB with 300 s, 0.4 MB
with 1,200 s, the most AWS allows.

**It can't be as long as one likes.** What is between the device and the
cloud forgets a silent connection: AWS's Network Load Balancer
[after 350 s](https://docs.aws.amazon.com/elasticloadbalancing/latest/network/update-idle-timeout.html)
by default, and mobile networks after
[under 10 minutes](https://web.eecs.umich.edu/~zmao/Papers/netpiculet.pdf) (11
operators in an older study) to
[30 minutes](https://developer.att.com/technical-library/network-technologies/network-timers).
A longer keep-alive also finds a dead connection later, and a command may
wait as long. And connecting again costs about as much as 18 pings.

So the reference applications use **300 s**. The cloud can change it for
each device, from 30 to 1,200 s (the `mqtt` domain, CFG-8), and
`ended.ping_timeout` in the report shows whether it was too long.

**Look for a second keep-alive below it.** The network stack may have one
of its own, for TCP, which the client doesn't control. The reference
board's does: `boards/mps2-an386/FreeRTOSIPConfig.h` sets
`ipconfigTCP_KEEP_ALIVE_INTERVAL` to 20 s, FreeRTOS-Plus-TCP's own default.
A probe and its answer are 80 bytes, so an idle device would send and
receive about 10 MB a month with it, and never let the radio sleep. **On
Ethernet that doesn't matter. On a mobile connection it cancels all that
300 s saves:** lengthen it there, or turn it off. It has a use: it finds a
dead connection within half a minute, also one that is only waiting to
close (architecture, R-19). Without it, that takes the client's own
timeouts, and a socket may be held longer: measure the heap again.

## 8. Why it was decided so

By the owner on 2026-12-27. Each decision with what speaks against it, so
that it can be judged again.

**JSON, with a number for each field.**
- *For:* the report is read when something is wrong, often by hand, with
  whatever tool is there. Databases and cloud rules read it as it is; for
  AWS IoT rules, only [JSON and Protobuf](https://docs.aws.amazon.com/iot/latest/developerguide/binary-payloads.html)
  were found. The registration is JSON too. (The configuration is CBOR
  because it is hashed and signed.)
- *Against:* CBOR would make each exchange 56 to 65% smaller. For 10,000
  devices with modems and an hourly report, that is about $160 a month.
- *The numbers* cost nothing now. Added later, with devices in the field,
  they would be a project.
- *Think again when* a product reports every 15 minutes or more often, or
  pays by the kilobyte, as on a satellite link. It needs no new topic: JSON
  begins with `{`, which no CBOR map does.

**Every hour, and at once with a problem.**
- *For:* the counters run on, so an hour loses nothing, and what is urgent
  doesn't wait.
- *Against:* a slow change shows up to an hour late, and a crash takes the
  last hour's numbers with it.
- *Think again when* a pilot has faults that an hourly report missed.

**300 s for the keep-alive.**
- *For:* 60 s is very aggressive, and 300 s the most realistic for most
  integrators. It saves 80% of the pings' data.
- *Against:* a dead connection is found after 5 minutes, not 1.
- *Think again when* commands must arrive within a minute (shorter), or
  `ping_timeout` stays at 0 in the field (longer).

**No report in place of every ping.** A ping is 181 bytes and free in the
clouds. A report is 311 to 1,159 bytes and has a price. What stays of the
idea: a report that is due replaces the ping nearest to it.

**Work and problems from every application.** It takes thought: each
product must decide what its work is. But without it, a dead application
behind a living connection looks healthy.

**The connection and the modem as parts of their own.** Wireless problems
dominate in many systems, strength misleads where it is noisy, and fleets
are mixed. It nearly doubles the report, and each modem needs work in its
driver.

**Not in the registration:** it would save a message, but a stable device
may register only once in weeks. **Not in the application's own messages:**
those differ from product to product, and a held device can't send them.

## 9. What is next

1. ~~The client's missing counters~~ done (HLT-3; [api-design.md](api-design.md),
   section 47).
2. ~~The module and its `health` domain~~ done (HLT-2, HLT-4, HLT-5, HLT-7;
   api-design.md, section 48). `iotc-ref --health` sends it.
3. The connection's and the modem's parts (HLT-6), tried with a simulated
   modem.
4. The report in the reference firmware too.
5. A pilot with real modems, in bad places too: a laboratory has a good
   signal. It should measure the data on the operator's bill, the battery
   with and without the report, how often connections end with 300, 600 and
   1,200 s, which fields each modem knows, and which faults the report showed
   beforehand. A number that nobody used then goes.

**Not solved:** the numbers from the last hour before a crash are lost.
Memory that survives a restart could keep them.
