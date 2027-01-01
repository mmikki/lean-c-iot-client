# Saving memory

Where the client's RAM and flash go, and what could make them smaller.
It is for whoever fits the client into a small device, and for choosing
what to improve next. The limits themselves are requirements MEM-1 to
MEM-6 in [requirements.md](requirements.md).

Measured on 2027-01-01 for a Cortex-M4: RAM in QEMU with
`scripts/memory.sh firmware`, flash with `scripts/size.sh`. Each saving
below says whether it was **measured**, **calculated** from measured
sizes, or **not measured**. Savings don't always add up: the pool only
gets smaller if its highest moment does.

## 1. Where it goes

**RAM,** with TLS 1.3, against MEM-1's 52 KiB (53,248 B):

| Part | Bytes | Share |
|---|---|---|
| Mbed TLS's pool, as built | 36,864 | 75% |
| `iotc_t`: MQTT buffer, queues, state | 4,608 | 9% |
| Platform layer, 3,072 of it the flash store's three buffers | 3,512 | 7% |
| The client task's stack, the part used | 2,824 | 6% |
| The client's static data | 1,614 | 3% |
| **The client** | **49,422** | 3,826 B left |

The largest single block is inside the pool: the 16 KiB buffer for one
incoming TLS record.

Beside the client, and not in MEM-1: the network stack 13,228 B (MEM-6),
registration 1,204 B, or 5,792 B with the reconciled configuration and one
domain, the health report 1,584 B if it is linked in, and the unused part of
each task's stack.

**Flash,** with TLS 1.2 only, against MEM-2's 96 KiB (98,304 B):

| Part | Bytes |
|---|---|
| Mbed TLS: cryptography | 42,285 |
| coreMQTT, MQTT 5 | 12,484 |
| Mbed TLS: TLS | 11,577 |
| Core | 11,413 |
| Mbed TLS: certificates | 7,139 |
| The rest of the client, with the platform layer | about 7,900 |
| **The client** | **92,837** |

TLS 1.3 brings it to 104,504 B. The C library, 10,670 B, isn't counted.

**The core, coreMQTT and the platform layer** have a budget of their own
in MEM-2, 32 KiB (32,768 B). They take 31,127 B, so 1,641 B are left. With
the registration module, which MEM-2 doesn't count, a product uses more of
the core: 31,907 B with the reconciled configuration.

**The health report** is counted apart, as it is optional: 5,343 B of flash,
and 8,412 B with the part about a modem.

## 2. What an integrator can choose today

These are build settings. Each gives something up.

| Choice | Saves | Gives up |
|---|---|---|
| TLS 1.2 only | 11,667 B of flash and 164 B of stack (measured) | TLS 1.3 |
| MQTT 3.1.1 (`IOTC_MQTT_V311`) | About 8.4 KB of flash (measured in PoC-2, for coreMQTT) | Reason codes, message expiry, and knowing that another device took the session |
| No flash store, on a device that keeps nothing or has a store of its own | About 3.4 KB of RAM (calculated), and LittleFS's flash | The reconciled configuration needs a store |
| Smaller `IOTC_MQTT_BUFFER` (1,024 B) | The difference, in RAM | The largest packet the device can receive |
| Smaller `IOTC_TX_QUEUE` (2,048 B) | The difference, in RAM | The largest packet it can send |
| Link-time optimisation (`IOTC_LTO`), with GCC. The client and coreMQTT only, not Mbed TLS | 3,480 B of flash (measured) | About 220 B of the client task's stack (measured: 3,020 B used, not 2,800), and easy debugging. Test the whole product with it: it can bring out faults that a build without it hides |
| Lower `IOTC_LOG_LEVEL` | Flash (not measured) | Detail when looking for faults |
| Smaller task stacks. The reference firmware's client task uses 2,824 of 6,144 B, and its telemetry task 600 of 4,096 B | Up to several KB of the device's RAM. MEM-1 doesn't show it, as it counts only what is used | Safety margin. Measure with the product's own callbacks and its updates first |
| Short certificate chains | About 1.2 KB of the pool for each certificate less (calculated) | Depends on the CAs |
| One trusted root | About 490 B of the pool, and 400 B of flash (measured with small roots on P-256, 2027-01-01) | A spare root is the way out when a CA's key is stolen ([cloud-guide.md](cloud-guide.md), section 2): better keep two |

**Don't shrink the pool because it looks unused.** Its highest use depends
on the certificates (measured, TLS 1.3, of 36,864 B):

| Certificates | Pool's highest use | Free |
|---|---|---|
| Small, as in most tests | 29,816 B | 7,048 B |
| The largest documented | 33,088 B | 3,776 B |

The largest are the server's as large as AWS IoT Core's on P-256 (1,140 and
727 B, read on 2026-12-24), the device's own three as large as its send
buffer takes (2,025 B), and two trusted roots.
`test_pool_with_a_clouds_certificates` checks that they fit.

**A 64-bit computer needs a larger pool,** as its pointers are twice the
size: 38,952 B with the largest certificates. The default there is 44 KiB
(45,056 B). Until 0.5.0 it was 38 KiB, which was too small for them.
`scripts/check.sh memory` checks it on every change; the device's pool is
checked before a release.

**When the pool runs out, the log says so:** `conn.failed` with the reason
`tls_memory` (`IOTC_REASON_TLS_MEMORY`). Try a larger `IOTC_TLS_POOL`
first. A hostile server can cause it too, with very large certificates. The
server gets the alert `unknown_ca`, if the pool ran out while its
certificate was checked. Up to 0.5.0 the reason was `tls_verify` then, as
if the certificate weren't trusted; it still is in a build of Mbed TLS
without the setting for `memory_buffer_alloc.c` in `CMakeLists.txt`. A
connection that is up takes nothing more from the pool. RSA chains are
larger, about 3,800 to 4,100 B, but the default build can't verify them.

## 3. What the project could improve

Largest saving of RAM first.

| # | Opportunity | Saves | Cost and risk | State |
|---|---|---|---|---|
| 1 | **Smaller TLS records with TLS 1.3 too** (TLS-9). The build option below has TLS 1.2 only | Nothing more: the same RAM, with the newer protocol | Waits for a fix in Mbed TLS (UP-19), or a patch of our own | Reported: [mbedtls#11161](https://github.com/Mbed-TLS/mbedtls/issues/11161) |
| 2 | **Shrink the TLS buffers after the handshake** (`MBEDTLS_SSL_VARIABLE_BUFFER_LENGTH`) | Not measured. RAM between handshakes only, so it helps only if something else can use the pool then | TLS 1.2 only, and only when the server agreed to `max_fragment_length`, so 1 comes first | Idea |
| 3 | **A smaller TLS send buffer** (2 KiB) when the device's certificates are small | Not measured. Going from 2 to 4 KiB cost 6.1 KB in the spike, so it may be more than the buffer itself | The device's certificates must fit it, so it can't be the default | Idea |
| 4 | **Smaller flash store buffers** (`IOTC_STORE_CACHE`, 1,024 to 512 B) | 1,536 B of RAM (measured) | The default records then take up to 25 of the store's 32 pages, not 12, and the owner's rule is to keep half free | Not recommended with today's flash layout |
| 5 | **No `snprintf` in the reconciled configuration** (`recon.c`) | Not measured. Flash, but only if nothing else in the product uses it | Small | Idea |

**Small TLS records are a build option,** off by default (TLS-9):
`-DIOTC_TLS_SMALL_RECORDS=ON`. The receive buffer is 4 KiB instead of 16,
and the client asks the server for records of at most 2 KiB
(`max_fragment_length`, RFC 6066). Measured on 2026-12-24 with the largest
documented certificates:

| | Default | Small records |
|---|---|---|
| Pool's highest use, Cortex-M4 in QEMU | 33,088 B | 20,604 B |
| Pool of the reference firmware | 36 KiB | 24 KiB |
| Client's RAM in use (MEM-1), Cortex-M4 | About 44 KiB | 31.9 KiB |
| Client's RAM with the pool as built | About 48 KiB | 35.9 KiB |
| Pool's highest use, 64-bit Linux | 38,952 B | 26,352 B |

Use it only with a server known to send small records:

| Server | Sends them |
|---|---|
| Mosquitto (OpenSSL) | Yes, tested |
| EMQX (Erlang/OTP) | Yes, tested |
| [lean-iot-gateway](https://github.com/mmikki/lean-iot-gateway) (rustls), from 2026-12-30 | Yes, tested by the gateway with client 0.8.0. It ignores the request, but sends every device records of at most 2 KiB |
| AWS IoT Core | Not known: its documentation doesn't say. Test it first |

- **If the server sends larger ones,** the first record larger than the
  buffer ends the connection, with the reason `tls_record`. A large message
  that the server keeps for the device then ends every new connection too.
  Small messages aren't safe either: EMQX, when not asked, joins them in
  records of up to about 5 KB.
- **The client can't check at the start** that the server agreed: Mbed TLS
  has no function that tells.
- **The server's certificates must fit in 4 KiB together,** as a handshake
  message must fit the buffer whole. AWS IoT Core's on P-256 take 1.9 KB.
  So must the names of the CAs whose devices the server accepts, which many
  servers send: at about 100 bytes each, there is room for 40.
- **It is TLS 1.2 only,** because of UP-19 in
  [upstream-issues.md](upstream-issues.md).

**The curve table went from window size 4 to 3** on 2026-12-24, measured with the measurement firmware
in QEMU, over TLS 1.2 and 1.3, with and without an intermediate
certificate. The times count instructions, so they compare the settings
and don't tell a real chip's milliseconds.

| Window size, fixed-point tables | Pool's highest use | Flash | Computing in the handshake | Longest step |
|---|---|---|---|---|
| 4, on (before) | 31,576 B | | | |
| **3, on (today)** | **1,756 B less** | 12 B more | 2 to 3% more | 3% more |
| 2, on | 2,464 B less | 430 B less | 8% more | 9% more |
| 4, off | 32 B more | 1,532 B less | 49 to 60% more | 41% more |
| 2, off | 2,456 B less | 2,102 B less | 67 to 80% more | 58% more |

Turning the fixed-point tables off isn't worth its cost: it saves no RAM.

**Already done,** so not worth looking for again: connecting without
coreMQTT's `MQTT_Connect()`, which saved 2,700 B of flash with MQTT 5
(2026-12-25; [api-design.md](api-design.md), section 44); the elliptic-curve tables
are half their default size, which saved 1,756 B of the pool; Mbed TLS uses the
device's own certificates and the trusted roots where they are, without
copying them; AES tables are in flash; the smaller SHA-256 is used; PSA
doesn't copy buffers (R-18); and unused algorithms, curves and certificate
features are left out.

## 4. Decided

By the owner on 2026-12-24, and done after 0.5.0:

- **MEM-1's budget went from 48 to 52 KiB.** The 48 KiB was set before the
  flash store, which takes 3.4 KB. The pool stays at 36 KiB.
- **A memory test with certificates of realistic sizes** was added
  (section 2). Before it, the need was calculated: about 35,350 B with the
  old curve tables, where 34,844 B are measured.
- **The curve table's window size went from 4 to 3,** with the pool still at
  36 KiB, so the saving is margin for larger certificates.

Recommended next: nothing urgent. The core, coreMQTT and the platform layer
have 1,641 B left, where 0.6.0 had 627.

## 5. Keeping this current

A change that takes up an opportunity moves its line to "Already done",
with the measured saving. New ideas get a line in section 3. The figures
in section 1 are updated at each release. What is planned, and what it
waits for, is in the open work list
([api-design.md](api-design.md), section 10.1).
