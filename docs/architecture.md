# High-level architecture

Status: **accepted as the working baseline** on 2026-12-07, after the
owner's review and PoC-1 and PoC-2. Proposals not yet decided stay
proposals (section 8). The design builds on the owner's initial sketch: an
OS-independent core with thin platform interfaces, and coreMQTT and Mbed TLS
as the libraries. The review made a strict event loop the goal (section 4.2), kept
the IDevID as the only identity, and asked for a dedicated proof of concept
of PKCS#11 signing (section 6.2) and of coreMQTT in the event loop (D-14).
Section 8 lists the decisions. PoC-1, PoC-2 and the spike in
[requirements.md](requirements.md), section 6, settle the open ones. Terms and requirement IDs are defined in requirements.md.

## 1. Main ideas

1. **The core knows nothing about the OS.** Connection state, sessions,
   timers and the public API are plain C structs and functions. The core
   gets time as a number, and reaches the network only through interfaces
   (PAL-2).
2. **Reuse proven libraries, and write only the glue.** coreMQTT encodes and
   decodes MQTT and keeps its packet state. Mbed TLS does TLS. The project writes the connection
   state machine, the identity layer and the PALs.
3. **A strict event loop.** All the client's work happens in one loop, in
   one task. The loop calls `iotc_step()`, which does a bounded amount of
   work that is due and returns the next deadline. The loop then waits until
   that deadline, network data or a wake-up. The wait is the only place that
   blocks, and nothing in the core needs a lock (section 4.2).
4. **Memory is fixed at build time.** Buffer sizes, queue lengths and
   subscription counts are build-time settings. The core and coreMQTT never
   call `malloc()`. Mbed TLS uses its own fixed pool (MEM-3).
5. **The private key stays in the token.** The client asks the token to
   sign, through PKCS#11, and never sees the key (ID-3).
6. **Modular, and a library by default.** The client is a library with
   optional modules, such as cloud profiles. Anything bigger, such as a
   Linux daemon, is built on the library only when a need justifies it.

## 2. Overview

```mermaid
flowchart TB
    App["Application<br/>(reference app or product code)"]

    subgraph Client["lean-c-iot-client"]
        API["Public API<br/>include/iotc/"]
        Core["Core<br/>connection state machine, session,<br/>command queue, timers"]
        Profiles["Cloud profiles<br/>AWS IoT Core, Azure, generic"]
        Reg["Registration and configuration,<br/>reconciled or simple<br/>(optional modules)"]
        MQTT["coreMQTT"]
        TLS["TLS transport<br/>Mbed TLS"]
        ID["Identity<br/>IDevID, PKCS#11 signing"]
    end

    subgraph PAL["PAL (one per platform)"]
        Net["Sockets and DNS"]
        Time["Monotonic clock,<br/>wait and wake-up"]
        Rand["Random bytes"]
        Log["Log output"]
    end

    Token[("Token<br/>secure element, TPM,<br/>TF-M or SoftHSM2")]
    OS["Linux, or FreeRTOS<br/>with lwIP or FreeRTOS-Plus-TCP"]

    App --> API --> Core
    App --> Reg --> API
    Core --> Profiles
    Core --> MQTT --> TLS --> Net
    TLS --> ID --> Token
    Core --> Time
    TLS --> Rand
    Core --> Log
    PAL --> OS
```

Dependencies only point down. [api-design.md](api-design.md) has the
modules in detail, with the public API. The core includes coreMQTT's headers but not
Mbed TLS's: it sees the TLS transport only as coreMQTT's
`TransportInterface_t` and a few connect and close functions.

## 3. Source layout

```
include/iotc/          public API (iotc.h), module interface, JSON,
                       registration, configuration (iotc_recon.h and
                       recon/, iotc_cfg_simple.h), forwarding,
                       the health report (iotc_health.h, iotc_health_modem.h),
                       build-time settings (iotc_config.h)
src/core/              state machine, session, command queue, modules
src/json/              JSON writer, and reader on coreJSON
src/reg/               registration (optional, REG-1)
src/recon/             configuration reconciliation, the default model
src/cfg_simple/        the simple configuration model, for teaching
src/fwd/               forwarding to a local broker (Linux)
src/health/            the health report (optional, HLT-2)
src/tls/               Mbed TLS transport, trust anchors, time policy
src/identity/          PKCS#11 identity, the IDevID checks, the signing bridge
src/profiles/          aws_iot.c, generic.c
pal/include/           the PAL interface
pal/linux/             BSD sockets, poll(), eventfd, clock_gettime()
pal/freertos/          FreeRTOS tasks and notifications, FreeRTOS-Plus-TCP;
                       token/, its PKCS#11 token on PSA
firmware/              the reference firmware, and its boot loader
boards/                board and emulator projects: mps2-an386 (QEMU),
                       nucleo-c5a3zg, linux-vm
app/                   the reference application: iotc-ref (reconciled)
                       and iotc-ref-simple; app/freertos/, its firmware
api/                   the device–cloud contract: asyncapi.yaml (shared),
                       asyncapi-recon.yaml, asyncapi-simple.yaml,
                       asyncapi-site.yaml (a draft), schemas/, check_api.py
third_party/           Unity, coreJSON, coreMQTT,
                       Mbed TLS 4.1 LTS, c-ares (Linux only): fetched and
                       pinned by commit by scripts/fetch.sh (CODE-3). Not git
                       submodules: this repository uses SHA-256 object IDs,
                       and git can't hold a submodule from a SHA-1 one.
tests/unit/            host unit tests of the core, with a fake PAL
tests/system/          pytest suites that use tiny-test-harness
scripts/               fetch.sh, check.sh (every check), podman.sh
Containerfile          the build and test environment
```

## 4. The core

### 4.1 The step function and the platform loop

[api-design.md](api-design.md) designs the whole public API; this is its
core:

```c
iotc_status_t iotc_init(iotc_t *c, const iotc_config_t *cfg, iotc_pal_t *pal);
iotc_status_t iotc_connect(iotc_t *c);
iotc_status_t iotc_publish(iotc_t *c, const iotc_msg_t *m, uint32_t *id);
iotc_status_t iotc_subscribe(iotc_t *c, iotc_sub_t *s);
iotc_status_t iotc_disconnect(iotc_t *c);

/* Does what is due at now_ms, returns the next deadline. */
iotc_status_t iotc_step(iotc_t *c, uint32_t now_ms, uint32_t *next_ms);
```

The loop is the same on every platform, and lives in the PAL or the
application:

```c
for (;;) {
    uint32_t next;
    iotc_step(&client, pal_now_ms(&pal), &next);
    pal_wait(&pal, next, iotc_wait_for(&client));   /* the socket, the deadline, or a wake-up */
}
```

Times are 32-bit milliseconds, as coreMQTT uses. They wrap after 49 days, so
every comparison uses wrap-safe subtraction, and unit tests run the clock
across the wrap. That holds for times less than 24.9 days apart, half the
clock: an older time looks like one ahead. So a time that is compared is
forgotten once it has passed, or kept up with the clock while idle, and
tests let weeks go by. What must count for longer is counted as it goes: the
days a kept publish has waited, for its expiry, and the time connected.

### 4.2 Rules of the loop

The owner chose a strict event-loop design, so that the client's behaviour
is safe and predictable (requirements, section 4.8). It is the goal. If
measurements show that a rule cannot be met in practice, the rule is
reconsidered on the basis of the numbers, not quietly broken. The rules:

1. **One owner.** Only the loop's task touches the client's state (EVT-1).
   Other tasks reach it only through the command queue (section 4.3).
2. **Only the wait blocks** (EVT-2). Sockets, TLS and the PAL return "would
   block" instead of waiting. The TLS handshake and the MQTT connection are
   steps of the state machine (section 4.4), not calls that wait for an
   answer. The loop sends CONNECT, made by coreMQTT's serializer, and reads
   CONNACK as it arrives. Only then is it given to coreMQTT's parser, so
   nothing waits (D-14, PoC-2).
3. **Bounded steps** (EVT-3). A step handles at most a set number of
   received packets and queued commands, then returns. Leftover work makes
   the next deadline "now", so the loop comes straight back after checking
   its timers.
4. **Short callbacks** (EVT-6). The application's callbacks run in the loop.
   They may call the API, which only queues a command, so a callback never
   re-enters the core.
5. **Deterministic** (EVT-7). The core reads time only from `now_ms`, and
   the outside world only through the PAL. The same inputs give the same
   behaviour, so unit tests replay any sequence with a fake PAL.
6. **Observable** (EVT-8). Each step's duration is measured, so the
   application can feed a watchdog from the loop and see steps that run too
   long.

**Where a step can still take long** (EVT-4). Some work cannot be split, and
runs to completion inside one step. These are listed, and their worst case
is measured on every reference device:

| Work | Why it cannot be split | Expected size | How to reduce it |
|---|---|---|---|
| The token's signature (`C_Sign`) | PKCS#11 calls are synchronous. | ms on Linux; tens to hundreds of ms on a secure element | Measure in PoC-1. A secure element is usually faster than signing in software on a Cortex-M. |
| ECDHE and verifying the server's certificate chain | Mbed TLS does each operation in one call. | Hundreds of ms on a Cortex-M4 | Prefer ECC server certificates (Amazon Root CA 3). The spike measured the chain check as the longest step. Mbed TLS 4.1's restartable ECC (`MBEDTLS_ECP_RESTARTABLE`) splits it and the ServerKeyExchange signature, but only for TLS 1.2 with ECDHE-ECDSA; ECDHE and TLS 1.3 are not split. In the spike ECDHE then became the longest step, about four fifths of the chain check, for 4.9 KB more code (spike, finding 14; UP-8). |
| Reading one TLS record | Mbed TLS reads and decrypts a whole record in one step while its bytes are in the socket (spike, finding 3). | Grows with the record, up to 16 KiB | Smaller records (TLS-9, R-3). |
| Name resolution on Linux | `getaddrinfo()` blocks. | Up to the resolver's timeout | Not a long step: the Linux PAL uses c-ares, driven by the loop (section 7, D-13). |

### 4.3 Calls from other tasks

`iotc_publish()` and the other calls can come from any task (API-2). They
check their arguments, put a command in a fixed-size queue, and call
`pal_wake()`. The next step takes commands from the queue. The queue is the
only shared data, and the PAL provides its critical section: a mutex on
Linux, `taskENTER_CRITICAL()` on FreeRTOS. If the queue is full, the call
fails at once (MQTT-5).

When the application calls the API from the client's own task, as the
reference application does on small devices, the queue costs nothing extra.

### 4.4 Connection state machine

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> Resolving: connect()
    Resolving --> TcpConnecting
    TcpConnecting --> TlsHandshake
    TlsHandshake --> MqttConnecting: handshake done
    MqttConnecting --> Connected: CONNACK accepted
    Connected --> Disconnecting: disconnect()
    Disconnecting --> Idle
    Resolving --> Backoff: failure or time limit
    TcpConnecting --> Backoff: failure or time limit
    TlsHandshake --> Backoff: failure or time limit
    MqttConnecting --> Backoff: refused or time limit
    Connected --> Backoff: lost, or no PINGRESP
    Backoff --> Resolving: delay over
```

Each state has a deadline (CONN-4). Every move into `Backoff` carries a
reason, which the application receives (CONN-5) and which is logged as an
event (LOG-2). The delay is the core's own full jitter, in 32 bits so it can reach
minutes (D-3), and resets after the connection has stayed up for a set time (CONN-3).

Some failures should not be retried at full speed, because retrying won't
help: a server certificate that fails verification, or a CONNECT refused as
not authorised. They use the maximum delay at once, and the application is
told, so that it can decide what to do. An identity that cannot work, such
as a certificate chain too large for the TLS send buffer, is refused before
the first attempt (section 6.3).

The backoff resets only after CONNACK, never after the TLS handshake alone.
With TLS 1.3 the client's side of the handshake ends before the server
checks the client's certificate, so a refusal arrives as a fatal alert
where CONNACK should be; the core reports a fatal alert in `MqttConnecting`
as a refused certificate. With TLS 1.2 the server's refusal usually reaches
the device as a reset, like a network fault (spike, finding 2).

### 4.5 Session

The core keeps:
- **Subscriptions:** a fixed table of topic filters, QoS and handlers. After
  a reconnect with `session present` false, the core subscribes again
  (MQTT-6).
- **Outgoing QoS 1 messages:** a fixed number of slots. Each holds the
  packet ID and a pointer to the application's buffer, which the
  application keeps until it is told the result (API-4, API-5). After a
  reconnect to a persistent session, the core resends them with DUP set,
  for the packet IDs coreMQTT lists (`MQTT_PublishToResend()`). After a
  lost session, it publishes them again as new messages (PoC-2). While the
  registration holds the gate, the application's wait (REG-8). One slot
  more than `IOTC_QOS1_SLOTS` is for the modules' own messages. coreMQTT
  5's own retransmit hooks would need a serialized copy of each message,
  which costs more RAM than the pointer.

## 5. Transport and TLS

The TLS transport implements coreMQTT's `TransportInterface_t` (`send`,
`writev`, `recv`) on top of Mbed TLS, and Mbed TLS reads and writes through the PAL
socket without blocking: `MBEDTLS_ERR_SSL_WANT_READ` and `WANT_WRITE` mean
"come back after the next wait". The handshake is stepped by the state
machine, so it does not block the core.

PoC-2 found two rules that keep coreMQTT from waiting
([poc/mqtt-event-loop](../poc/mqtt-event-loop/README.md)):
- `send` and `writev` take a whole MQTT packet into a fixed send queue, or
  fail and take nothing. They never return 0, because coreMQTT calls again
  while they do. The core checks for room before it hands coreMQTT a
  packet, so a full queue means waiting for the socket, not a failure.
- The loop also wakes for bytes already read but not yet handled:
  coreMQTT's buffer, and Mbed TLS's decrypted record, which `poll()`
  cannot see.

PoC-1 found that a TLS 1.2 handshake took 45 ms instead of 5 ms on Linux,
because Mbed TLS writes the client's last handshake messages separately and
Nagle's algorithm holds them back. The socket PAL sets `TCP_NODELAY`, or the
transport gathers the handshake's writes (lwIP and FreeRTOS-Plus-TCP need
the same check).

**Configuration** (Mbed TLS build settings, kept in `src/tls/`; decided
in D-15 from the spike's `config/trim`):
- TLS 1.2 client, and TLS 1.3 when enabled (TLS-2, TLS-3).
- By default one cipher suite for each version, on P-256 and SHA-256:
  ECDHE-ECDSA with AES-128-GCM for TLS 1.2, and `TLS_AES_128_GCM_SHA256`
  for TLS 1.3 (TLS-6). No RSA, CBC, renegotiation, session tickets, server
  code or X.509 writing. Other suites, P-384 and RSA (ID-5, TLS-7) are
  build options, each measured against MEM-2 (R-4, R-14).
- Separate receive and send buffer sizes. The receive buffer must hold a
  full 16 KiB record unless the server agrees to smaller ones (TLS-9; the
  build option `IOTC_TLS_SMALL_RECORDS`, with 4 KiB). The
  send buffer is 2 KiB by default. Mbed TLS doesn't fragment outgoing
  handshake messages, so the client's Certificate message must fit it:
  about 2,030 bytes of certificates (R-13). The identity checks that at
  start (section 6.3). 4 KiB is the build option for larger chains.
- With TLS 1.2 only, the server's certificate is not kept after the
  handshake. TLS 1.3 requires keeping it (`MBEDTLS_SSL_KEEP_PEER_CERTIFICATE`;
  spike, finding 9).
- PSA doesn't copy callers' buffers (`MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS`;
  owner, 2026-12-12, R-18). With the copies, decrypting a record took two
  more blocks of its size from the pool, and a record over about 3.5 KB
  failed with the connection. The copies guard buffers another party can
  change during a call, across a trust boundary such as TF-M's; no build
  here has one. A build with TF-M must turn them back on, and size its
  pool for two more full records.
- No restartable ECC (D-16).
- Memory comes from `MBEDTLS_MEMORY_BUFFER_ALLOC_C`, a fixed pool (MEM-3),
  sized from the measured peak plus the pool's own overhead (R-15).

**Time** (TLS-8): the transport asks the PAL for the wall-clock time. If the
PAL has none yet, the firmware's build time is used as the earliest
possible time. That catches only certificates that expired before the
firmware was built. Full date checks start once SNTP or the network
provides the real time.

## 6. Identity and keys

### 6.1 The identity interface

```c
/* src/identity (sketch) */
typedef struct {
    iotc_status_t (*open)(void *ctx);                    /* read-only session */
    iotc_status_t (*cert_chain)(void *ctx, const uint8_t **der,
                                size_t *len, size_t index);
    iotc_status_t (*key_type)(void *ctx, iotc_key_type_t *type);
    iotc_status_t (*sign_hash)(void *ctx, const uint8_t *hash, size_t hlen,
                               uint8_t *sig, size_t *slen);
    void          (*close)(void *ctx);
} iotc_identity_t;
```

The only full implementation is **PKCS#11** (ID-1). It opens a read-only
session (ID-4), logs in with the PIN if the token needs one (Q-9), finds the
key and certificates by label or ID (ID-9), and calls `C_Sign` for every
signature. On Linux, it loads the token's library by path; on FreeRTOS, the
token's library is linked in. The interface is kept this small so that a PSA
Crypto key store, such as TF-M on the STM32U5, can be added later without
touching TLS or the core.

### 6.2 How Mbed TLS signs with a PKCS#11 key

This is the main technical risk (R-1). Mbed TLS 3.0 and later have no
PKCS#11 support of their own. Mbed TLS 4.0 moved all cryptography into
TF-PSA-Crypto, and removed the old ways to plug in a key, such as
`MBEDTLS_PK_RSA_ALT` and `MBEDTLS_PSA_CRYPTO_SE_C`.

| Option | How | For | Against |
|---|---|---|---|
| A. Custom `pk` context | Fill in a private Mbed TLS structure with our own sign function, as FreeRTOS's PKCS#11 transport does. | Little code. Works in 3.6. | Uses Mbed TLS internals. Breaks in 4.0. |
| **B. PSA opaque driver** (proposed) | A small PSA driver whose `sign_hash` calls the identity interface. The TLS layer gets a PSA key ID, wrapped as a `pk` context. | The supported way in both 3.6 and 4.0. Works for any token. | Driver registration needs Mbed TLS's driver-wrapper code generation. More build work. |
| C. TF-M or a vendor PSA driver | Use the platform's own PSA key store instead of PKCS#11. | No bridge to write on those boards. | Not PKCS#11. The owner keeps it as the fallback if PKCS#11 goes badly in PoC-1, or has a limitation on FreeRTOS we can't work around. |

PoC-1 showed that option B works on Mbed TLS 3.6.8 and 4.3.0, on Linux
with SoftHSM2 and on FreeRTOS in QEMU, with the same driver
([poc/pkcs11-signing](../poc/pkcs11-signing/README.md)). It needs a small
patch to Mbed TLS's dispatch templates, carried until upstream generates
`sign_hash` for out-of-tree drivers (upstream-issues.md, UP-5).

A software token on the same Mbed TLS, such as the QEMU build's token
(Q-2), signs with Mbed TLS's own cryptography. A signature then goes from
Mbed TLS's TLS layer, through the PSA driver and PKCS#11, back into Mbed
TLS, re-entering the PSA core. PoC-1 showed that this works, with one rule
for the driver (R-9). A real secure element's PKCS#11 library does not have the
problem.

### 6.3 The IDevID

The client checks what it needs from the certificate when it opens the
identity: the key type is one it supports (ID-5), the key in the token
matches the certificate's public key, and the certificate parses with the
802.1AR fields (ID-7), and the client's Certificate message, the IDevID
and the CA certificates stored with it, fits the TLS send buffer (ID-12,
R-13). It never changes the token (ID-4). If any check fails, the client
reports it and does not try to connect, since retrying won't help.

The certificates are read from the token at their own length, and Mbed TLS
parses them where they are, without a second copy (spike, finding 8). A
manufacturer's CA certificate needs a Subject Key Identifier, as RFC 5280
requires: strict verifiers, such as current OpenSSL with
`VERIFY_X509_STRICT`, refuse a chain without one (spike, finding 1).

The IDevID is the only identity, and is found by its label or ID in the
token (ID-9). The owner decided to add an LDevID only when a concrete need
justifies a second identity (ID-8, Q-3). Nothing above the identity layer
depends on which certificate it is, so that change would stay inside this
layer.

For AWS IoT Core's just-in-time registration (CLOUD-5), the client needs
nothing special: it presents the IDevID and the chain stored with it (ID-6).
AWS closes the first connection while it registers the certificate, and the
normal reconnect brings the device back (CONN-3).

## 7. Platform layer

`pal/include/iotc_pal.h` is the contract. Every function takes the PAL's
own state, so unit tests can use a fake PAL with a fake clock (EVT-7), and
the PAL owns the client's one socket. In outline:

```c
/* pal/include/iotc_pal.h (outline) */
int      pal_resolve_start(iotc_pal_t *p, const char *host);   /* EVT-5 */
int      pal_resolve_poll(iotc_pal_t *p, iotc_addr_t *out);   /* or "pending" */
int      pal_sock_connect(iotc_pal_t *p, const iotc_addr_t *a, uint16_t port);
int      pal_sock_connect_poll(iotc_pal_t *p);                       /* or "pending" */
int      pal_sock_send(iotc_pal_t *p, const uint8_t *b, size_t n);   /* never blocks */
int      pal_sock_recv(iotc_pal_t *p, uint8_t *b, size_t n);         /* never blocks */
void     pal_sock_close(iotc_pal_t *p);
uint32_t pal_now_ms(iotc_pal_t *p);
void     pal_wait(iotc_pal_t *p, uint32_t deadline_ms, unsigned want);
void     pal_wake(iotc_pal_t *p);              /* from any task */
iotc_status_t pal_random(iotc_pal_t *p, uint8_t *b, size_t n);
iotc_status_t pal_wall_time(iotc_pal_t *p, int64_t *unix_s);   /* fails if unknown */
void     pal_log(iotc_pal_t *p, const iotc_log_event_t *e);
void     pal_lock(iotc_pal_t *p); void pal_unlock(iotc_pal_t *p);  /* from any task */
iotc_status_t pal_device_info(iotc_pal_t *p, iotc_json_writer_t *w);  /* REG-10 */
iotc_status_t pal_health(iotc_pal_t *p, iotc_json_writer_t *w);       /* HLT-1, with the health module */
iotc_status_t pal_segments(iotc_pal_t *p, uint32_t *sent, uint32_t *resent);   /* HLT-6, the same */
```

| Function | Linux | FreeRTOS |
|---|---|---|
| Sockets | BSD sockets, `O_NONBLOCK` | lwIP sockets, or FreeRTOS-Plus-TCP with zero timeouts |
| Name resolution | c-ares, driven by the loop: its sockets are added to the `poll()` set, and its timeout to the loop's deadline. No thread. | The stack's lookup with a callback: lwIP's `dns_gethostbyname()`, or FreeRTOS-Plus-TCP's `FreeRTOS_gethostbyname_a()`. |
| Wait and wake | `poll()` on the client's socket, c-ares's sockets and an `eventfd` | `ulTaskNotifyTake()` with a timeout. The TCP/IP stack's socket callback and `pal_wake()` both notify the task. |
| Clock | `clock_gettime(CLOCK_MONOTONIC)` | `xTaskGetTickCount()` converted to ms |
| Random | `getrandom()` | The board's hardware random number generator |
| Log | JSON lines on stderr, which the harness reads | Compact events on a UART, or JSON lines in QEMU |

One socket needs no `epoll` or libev: `poll()` is enough on Linux, and is
smaller. The PAL stays under the 500-line target (PAL-6). The spike's
socket layer for FreeRTOS-Plus-TCP is 1.4 KB of code.

FreeRTOS-Plus-TCP differs from POSIX in three ways the PAL hides (spike,
finding 11): `FreeRTOS_select()` reports a connecting socket as writable
before it is connected, so the PAL asks `FreeRTOS_issocketconnected()`;
there is no `SO_ERROR`; and `FreeRTOS_closesocket()` drops unsent data, so
the PAL shuts the socket down and releases it once the peer has closed or
after a time limit, or the last DISCONNECT and close_notify are lost.

A fourth the PAL doesn't hide: FreeRTOS-Plus-TCP never asks the DNS server
for a name without a dot, or one that ends in `.local`, so the server's host
has to be a full name or an address (`pal/freertos/iotc_pal_freertos.h`).

The network stack's RAM is the integrator's, budgeted apart (MEM-6). The
client documents what it needs: IPv4 and TCP, one socket while connected
(two briefly while a closed one finishes sending), one socket set, and a TCP
window of at least one segment each way. FreeRTOS-Plus-TCP configured that
way needs about 12 KB; FreeRTOS's demo settings take 99 KB.

## 8. Design decisions

Decisions marked **decided** were made by the project owner. The others are
proposals.

| ID | Proposal | Main reason | What could change it |
|---|---|---|---|
| D-1 | **Decided:** authenticate with a client certificate through PKCS#11. | Keys stay in hardware, behind one standard interface on every platform. | |
| D-2 | **Decided:** the device certificate is an IEEE 802.1AR IDevID. | A standard, manufacturer-installed identity that needs no separate provisioning step. | |
| D-3 | Use coreMQTT for MQTT: 5.0.x for MQTT 5, the default, and 2.3.x for the MQTT 3.1.1 build (MQTT-1, MQTT-2). **Changed by the owner on 2026-12-08:** reconnect delays no longer come from backoffAlgorithm, whose delays are 16-bit milliseconds, at most 65 s, short of the minutes the `mqtt` domain allows. The core computes the same full jitter in 32 bits (api-design.md, section 15, 6a). | Small, no dynamic memory, OS-independent, and formally checked by AWS. MIT licence. coreMQTT 5.x speaks only MQTT 5, so 3.1.1 needs 2.3.x (PoC-2). | coreMQTT 2.x is no longer maintained: then decide whether the 3.1.1 build stays. |
| D-4 | **Decided after PoC-1:** use the Mbed TLS 4.1 LTS (with TF-PSA-Crypto 1.1). | 3.6 LTS is supported only until March 2027, and 4.1 LTS until March 2029. PoC-1's driver works on 4.1.2 unchanged (PoC-1, finding 13). Vendor SDKs are moving to 4.x. corePKCS11 needs Mbed TLS 3, so the QEMU build gets its own software token (Q-2). | A target board's SDK supports only Mbed TLS 3.6: then a 3.6 build for that board, which PoC-1 showed the same driver supports. |
| D-5 | Sign through a PSA opaque driver (section 6.2, option B). **Proven by PoC-1** on Mbed TLS 3.6 and 4, on Linux and FreeRTOS. | The supported way to use an external key in Mbed TLS 3.6 and 4.0. | PoC-1 goes badly, or PKCS#11 has a limitation on FreeRTOS: then the platform's PSA key store (option C). |
| D-6 | **Decided:** a strict event loop: one task, driven by deadlines, where only the wait blocks and every step is bounded. Other tasks use a command queue (section 4.2). | Safe and predictable: no locks in the core, the same model on Linux and FreeRTOS, and easy to unit test with a fake clock. | Measurements show a rule cannot be met in practice, such as a step that cannot be split being too long (R-8). Or an application needs to publish faster than one task can serve. |
| D-7 | All limits are build-time settings, and all memory is fixed. | Predictable memory, which is the project's main quality goal. | A Linux application needs limits it can only know at run time. |
| D-8 | Cloud-specific behaviour lives in profiles and optional modules, not in the core. | Keeps the core small and the client usable with any MQTT server (CLOUD-1, CLOUD-4). | |
| D-9 | Use `poll()` on Linux, not `epoll` or libev. | One socket needs nothing more, and it adds no dependency. | The Linux build grows to many connections. |
| D-10 | **Decided:** log events with IDs and typed fields, formatted by the PAL. The client logs numbers only; names come from one list, linked by a PAL that prints them (Linux), or added on the host by `scripts/log_decode.py` from a UART's compact records (owner, 2026-12-08; docs/log-events.md). | Small on microcontrollers, and checkable by the harness through a log contract (LOG-2). | |
| D-11 | **Decided:** use the IDevID directly for every connection. Add an LDevID only when a concrete need justifies it. | No enrollment infrastructure is needed, and nothing requires a second identity today. | A use case or requirement for a separate operational identity, such as privacy or an operator's own CA. |
| D-12 | **Decided:** a modular solution, delivered as a library by default. | Products link only what they use. Anything bigger must justify itself. | A product needs a shared client for several local programs. |
| D-13 | Main candidate: c-ares for name resolution in the Linux PAL, driven by the loop. On FreeRTOS, the TCP/IP stack's lookup with a callback. | Keeps DNS in the loop without a thread, and fits devices whose DNS setup is strictly controlled, where the client can be given its servers directly. MIT licence. | The device's DNS setup is not under our control, such as `nsswitch.conf` with mDNS or LDAP, which c-ares does not follow: then `getaddrinfo()` in a helper thread. Or c-ares's size or memory use is too much for small Linux devices, even with the bounded allocator the PAL gives it (MEM-3). The spike: c-ares 1.34.9 in the loop works, and holds 3 to 4 KB, but allocates 128 KiB for the length of each lookup (spike, finding 5; upstream-issues.md, UP-7), which a small bounded pool can't give. |
| D-14 | **Decided, proven by PoC-2:** send CONNECT and read CONNACK as steps of the state machine. The loop sends CONNECT with coreMQTT's serializer and reads CONNACK, whose length MQTT 5 gives in its header; then `MQTT_Connect()` runs with the transport replaying them, and does its own session handling. Public API only, with coreMQTT 5.0.2 and 2.3.1. **Changed by the owner on 2026-12-25 for MQTT 5:** the client gives the CONNACK to coreMQTT's parser and sets coreMQTT's context itself, as `MQTT_Connect()` does, for 2.7 KB less flash (api-design.md, section 44). MQTT 3.1.1 still replays. | `MQTT_Connect()` waits for CONNACK, which breaks EVT-2. No coreMQTT version, 5.0.2 included, connects without waiting. | A coreMQTT version that connects without waiting, or one whose `MQTT_Connect()` no longer sends one CONNECT and reads one CONNACK (with 3.1.1, the step detects that). Any new coreMQTT 5: the build stops until this is reviewed (maintaining.md, section 4). |
| D-15 | **Decided after the spike:** the default Mbed TLS configuration is the spike's `config/trim`: TLS 1.2 and 1.3, ECDHE-ECDSA on P-256 with AES-128-GCM and SHA-256, a 16 KiB receive and 2 KiB send buffer, and PSA's buffer copies on (section 5; off since 2026-12-12, R-18). TLS 1.3 off, a 4 KiB send buffer, P-384 and RSA are build options, each measured. | It is what meets MEM-1 and MEM-2: 38.9 KB of RAM and 95.2 KB of code, against 324.8 KB with Mbed TLS's defaults (spike, finding 7). | A cloud service that presents an RSA chain (R-14), or devices whose certificates don't fit 2 KiB (R-13). |
| D-16 | **Decided after the spike:** no restartable ECC (`MBEDTLS_ECP_RESTARTABLE`) in the first version. | In Mbed TLS 4.1 it splits only TLS 1.2's certificate checks: ECDHE, which isn't split, is then the longest step, about a fifth shorter, for 4.9 KB of code, which with TLS 1.3 takes the client over MEM-2 (spike, finding 14). | Mbed TLS splits ECDHE too (UP-8), or a reference device's longest step is too long for its watchdog or timers (R-8) and TLS 1.2 only is acceptable there. The transport change is small: `MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS` as one more "call again". |
| D-17 | **Decided:** every boundary has one written contract, checked from both sides: the C headers, the PAL header, the log events, and for the device–cloud interface an AsyncAPI 3.0 document with JSON Schemas (draft-07, which AsyncAPI's tools read) in `api/`. A contract changes first, and the code follows (api-design.md, section 1). | Implementation and tests can go ahead in parallel, and can't drift apart: the schemas' examples are test vectors for the device, and the system tests validate every message both ways. | A tool chain that makes the AsyncAPI document a burden, such as no maintained validator. |
| D-18 | **Decided:** optional modules hook into the client through one module interface (`iotc_module.h`): connection hooks, their own deadlines in the loop, publishes of their own, and a gate on the application's publishes (api-design.md, section 4.5). | The registration module needs no access to the core's internals, and later modules (shadow, forwarding) use the same interface. The gate keeps the device's states apart (REG-8). | A module that needs more than these hooks. |
| D-19 | **Decided on 2026-12-08, as technical debt:** each module subscribes to exactly the topics it reads, such as registration's `c2d/{serial}/register/ack` (REG-4) and a configuration model's, `c2d/{serial}/cfg/#` or the simple model's `c2d/{serial}/config/+`, and a received message goes to the first subscription that matches (api-design.md, sections 4.3 and 15). | Overlapping filters would take each other's messages, depending on the order they were subscribed in, and a server may send a message once for each matching filter. With exact filters nothing overlaps, at the cost of a SUBSCRIBE for each filter. **The debt:** it doesn't scale. Every filter costs a SUBSCRIBE and its SUBACK on each new session, a place in the subscription list, and one of the subscriptions a cloud service allows per connection; and an application must keep clear of every module's topics. **The better design:** the client holds one wildcard subscription, `c2d/{serial}/#`, and the modules and the application register handlers for the topics they care about, which the client looks up when a message arrives. | Many modules, or a module with many topics; a cloud service's limit on subscriptions per connection; or the first module after registration (such as a shadow or forwarding). |

## 9. Main risks

| ID | Risk | How to reduce it |
|---|---|---|
| R-1 | Signing with a PKCS#11 key in Mbed TLS takes more work than expected, or differs between 3.6 and 4.0. | **Mostly retired by PoC-1:** option B works on 3.6.8 and 4.3.0 with the same driver. What remains is an 18-line patch to Mbed TLS's dispatch templates, carried until upstream generates `sign_hash` for out-of-tree drivers. |
| R-2 | coreMQTT's `MQTT_Connect()` waits for CONNACK in a loop, which would block the core. | **Retired by PoC-2**, with coreMQTT 5.0.2 and 2.3.1: `MQTT_Connect()` still does all its session handling, on a CONNACK the loop has already read, so nothing is duplicated. Since 2026-12-25 the client does that handling itself with MQTT 5 (D-14), compared with `MQTT_Connect()`'s by `test_connack_same.c` and `fuzz_connack.c`. Resent QoS 1 messages with DUP after a reconnect, and subscribing again after a lost session, work (MQTT-6). With MQTT 5 the client states its maximum packet size, so the broker never sends a larger message (MQTT-8). With 3.1.1, such a message drops the connection if its rest has not arrived yet; the core must skip it itself. **Done** in step 3e: the core's recv answers coreMQTT 2.3.1's reads of such a message at once, and the transport drops it as it arrives (api-design.md, section 12). |
| R-3 | The cloud service ignores requests for smaller TLS records, so the 16 KiB receive buffer stays. | Test against AWS IoT Core in the spike. MEM-1 allows 16 KiB, and the spike's client now fits MEM-1 with it (R-12). |
| R-4 | Memory targets (MEM-1, MEM-2) are missed with TLS 1.3 or RSA keys. | Measure each combination on the reference devices, and make TLS 1.3 and RSA build-time options. The spike: TLS 1.3 costs 11.8 KB of code on a Cortex-M4; with it the client is 95.2 KB, within MEM-2's 96 KiB. Restartable ECC adds 4.9 KB, which only a TLS 1.2-only build has room for (88.3 KB; spike, finding 14). With the PAL (about 1.9 KB, from the spike's FreeRTOS socket layer) the client with TLS 1.3 is about 97.1 KB: 1.2 KB from the limit, before the public API, command queue, subscriptions and profiles. The owner decided to measure MEM-2 in MEM-1's configuration, TLS 1.2, and report TLS 1.3 beside it (about 85.3 KB, 13 KB to spare); the C library (14.3 KB) is not counted (Q-11). |
| R-5 | Each board's PKCS#11 library behaves a little differently. | Test the identity layer against SoftHSM2, tpm2-pkcs11, the QEMU software token and one secure element. Keep the PKCS#11 calls we use few. **tpm2-pkcs11 done in software** on 2026-12-09: the system tests pass with the IDevID in a tpm2-pkcs11 1.9.1 token on swtpm, behind tpm2-abrmd as the Pi's kernel resource manager would be (`scripts/check.sh tpm`; the token is tiny-test-harness's `TpmToken` since its 0.7.0). The client needed no change. Found: tpm2-pkcs11 creates every EC key able to decrypt as well as sign, and refuses a sign-only template with an error that names CKA_VERIFY; the client only signs. Without a resource manager, the TPM's object slots fill up while the token is set up. Left for the Pi: how a factory's IDevID, which TCG keeps under the TPM's endorsement hierarchy at a persistent handle, gets into a tpm2-pkcs11 token. |
| R-6 | Using the IDevID directly for every connection lets anyone who sees the TLS handshake identify the device. With TLS 1.2, the client certificate is sent unencrypted. | Accepted for now (D-11). TLS 1.3 encrypts the client certificate (TLS-3). Revisit if a product has privacy requirements. |
| R-7 | The vendor SDKs on the hardware boards bring their own versions of FreeRTOS, lwIP and Mbed TLS. | Keep the PAL thin, and test with the vendor's versions as well as ours. |
| R-8 | A step that cannot be split, such as a signature or ECDHE, takes long enough on a slow device to delay timers or trip a watchdog. | Measure the worst case on every reference device (EVT-4), and size keep-alive and watchdog times from the numbers. The spike found the longest step is verifying the server's certificate chain (2.2 to 3.3 ms on x86-64), not the signature (0.2 ms in SoftHSM2). Restartable ECC splits the chain check with TLS 1.2 only, and ECDHE is then the longest step, about a fifth shorter in QEMU (spike, finding 14), so it is not used (D-16). In QEMU the steps compare as: the chain check 47 ms, ECDHE 37 ms, a handshake 155 ms of CPU; the devices' own numbers decide. |
| R-9 | On FreeRTOS with corePKCS11, signing re-enters Mbed TLS's PSA core from inside a PSA driver. Also, corePKCS11 supports only Mbed TLS 2.x and 3.x (PoC-1). | **Answered by PoC-1, on Linux and on FreeRTOS in QEMU:** re-entry from the driver's `sign_hash` works on 3.6 and 4, with and without Mbed TLS's mutexes, and on FreeRTOS mutexes with both corePKCS11 (3.6) and a stub token (4). corePKCS11's `C_Initialize` re-initialises PSA's global mutexes, leaking three per call: initialise it once per boot, before any other PSA use. Rule: `get_builtin_key` and `get_key_buffer_size` must never call PSA or the token, because the core holds its key slot mutex there; in a threaded build that deadlocks. With Mbed TLS 4, corePKCS11 is not an option. |
| R-10 | coreMQTT 5.x is new (5.0.0 in March 2026). PoC-2 found two bugs in 5.0.2, both still on its main branch: a missing Request Problem Information is taken as 0, not 1, so an acknowledgement with properties drops the connection; and the properties of acknowledgements and DISCONNECT cannot be read. | The client works round both (poc/mqtt-event-loop, findings 1 and 2). Report them (upstream-issues.md, UP-1 and UP-3), and keep the MQTT 5 tests that found them. The security tests found a third: DISCONNECT 0x9F is refused as a bad packet (UP-10), fixed by a one-line patch that `scripts/fetch.sh` applies until upstream has it. |
| R-11 | MQTT 5 makes MEM-2's 24 KiB for the core, coreMQTT and PAL tight: coreMQTT 5.0.2 alone is 13.4 KB on a Cortex-M4, against 5.0 KB for 2.3.1. | Measure the core and PAL in the spike. If they need more than about 10 KB, revisit MEM-2 with the owner. **Retired** by the spike: the core and its PAL glue are 5.9 KB, and with coreMQTT and backoffAlgorithm 19.9 KB, on a Cortex-M4. With the PAL, about 21.8 KB of MEM-2's 24 KiB: 2.8 KB is left for the public API, command queue, subscriptions and profiles, which the spike doesn't have. Re-measure as the core is built. **Reopened** in step 3: with all of the core and AWS IoT Core's profile, 25.3 KB at `-Os`, 0.7 KB over MEM-2, after the log text was removed (LOG-3) and the log fields were built in place; 20.9 KB with link-time optimisation. The owner accepted the overrun for now, to look into again if it becomes a real problem (2026-12-08; api-design.md, section 12). The MQTT 3.1.1 build is 15.9 KB, within MEM-2. **Decided by the owner on 2026-12-22:** the overrun had grown unseen with the core, to 31.3 KB with the FreeRTOS PAL, 6.7 KB over 24 KiB, as nothing checked it. MEM-2's first budget is now 32 KiB, and `scripts/check.sh`'s step `size` fails a change that passes either budget, so further growth is the owner's decision. A size pass found little to remove (46 B, one walk of a packet's properties in place of two): the growth is features, most of them the security work of CONN-9, CONN-10 and CLOUD-8. Logging off would save 1.9 KB, and the MQTT 3.1.1 build is within 24 KiB; link-time optimisation stays an option, not the measure. |
| R-12 | MEM-1's RAM budget, 48 KiB then and 52 KiB since 2026-12-24, is missed with 16 KiB TLS records: an estimate from PoC-1's firmware gave about 57.8 KB on a Cortex-M (spike, finding 7). | **Mitigated** by the spike, measured on its own client in QEMU (Cortex-M3, trimmed Mbed TLS, TLS 1.3, 16 KiB records): 38.9 KB, of which Mbed TLS's heap peak is 30.0 KB. That is with the certificate copies sized to the certificates, coreMQTT's buffer at 1 KiB, and a 2 KiB TLS send buffer (R-13). PSA's copies of callers' buffers, an optional saving of 1.9 KB at first (owner, 2026-12-07; spike, finding 10), are off since 2026-12-12: with them, a full record doesn't fit the pool (R-18). The network stack is budgeted apart and reported beside it (requirements, MEM-6): FreeRTOS-Plus-TCP configured for the client needs about 12 KB (11.9 KB), against 99 KB with FreeRTOS's demo settings, so client plus network stack is about 50.8 KB. Smaller records (R-3) would save 12 KB more. |
| R-13 | The device's certificates don't fit the TLS send buffer. Mbed TLS doesn't fragment outgoing handshake messages, so the client's Certificate message (the IDevID and its CA) must fit `MBEDTLS_SSL_OUT_CONTENT_LEN`: with the trimmed configuration's 2 KiB (R-12), about 2,030 bytes of certificates. Typical ECC IDevIDs fit; a chain with long names, policies or many extensions may not, and then every handshake fails. | Choose the send buffer from the device's own certificates, and document the limit for integrators. A 4 KiB send buffer holds about 4,080 bytes of certificates and costs about 6.1 KB more heap at the peak; the spike's client would then need about 45.0 KB, still within MEM-1. The spike's client counts the message at start, logs it and the limit, and refuses a chain that doesn't fit by name (`identity.error`), instead of failing every handshake and retrying forever; a test checks the count against Mbed TLS at the exact limit (spike, finding 7). Check the reference devices' certificates. |
| R-14 | The cloud service presents a server certificate chain signed with RSA, which the default configuration cannot verify: it has no RSA (D-15). AWS IoT Core's endpoints chain to Amazon Root CA 1 (RSA) or Root CA 3 (ECC) (TLS-7). | Find out in milestone 3 which chain AWS IoT Core presents to a client that offers only ECDSA. If RSA is needed, measure RSA verification alone (no RSA keys or signing) against MEM-2. |
| R-15 | Mbed TLS's fixed pool needs more than its measured peak. The spike counted the bytes Mbed TLS asked for (30.0 KB at the peak), not what `MBEDTLS_MEMORY_BUFFER_ALLOC_C` needs for them: each block's header, and fragmentation over many reconnects. | Measure the smallest pool that passes the system tests and MEM-4's reconnects, in the client build. The memory budget (requirements, section 5) holds 35 KiB for it. **Retired** in step 7e: on QEMU's Cortex-M4, the peak with block headers is at most 33.5 KB (TLS 1.3, with a server that sends an intermediate CA). It is the same after 1,000 reconnects. The owner set the pool to 38 KiB (2026-12-09; api-design.md, section 17), and the reference firmware's to 36 KiB once its store's buffers came (2026-12-15; api-design.md, 25.11). With a real cloud's certificate sizes and the device's own at their limit, the peak is 33.1 KB on the Cortex-M4, and 39.0 KB on 64-bit Linux, whose default pool became 44 KiB: measured on 2026-12-24 with smaller curve tables ([memory.md](memory.md), section 2). |
| R-16 | A QoS 1 message resent on a resumed session reached the cloud before the new connection's registration was answered, past the gate (REG-8). A cloud that had held the device in between still received it. Found in step 6d's system tests, and accepted by the owner on 2026-12-08. The rule that a device is limited until released (CLOUD-7) came later, and the two clashed. Seen on 2026-12-29: with MQTT 5, Mosquitto and EMQX refuse the message (0x87); with MQTT 3.1.1, Mosquitto acknowledges it and drops it, and the device takes it as delivered; a server that closes the connection for it ended each new connection the same way. | **Closed: decided by the owner on 2026-12-29.** The core holds the application's resends until the module opens the gate (api-design.md, section 53). Devices of release 0.7.0 and earlier still send them at once: cloud guide, section 3. |
| R-17 | Two devices with the same identity, such as a cloned IDevID, take the session from each other. With MQTT 5 the server says so (DISCONNECT 0x8E, session taken over), and each waits the refused delay (CONN-9). With MQTT 3.1.1 the server just closes the connection, which looks lost, so they reconnect at the normal backoff and keep replacing each other, at the cloud's cost. Found in the security tests (api-design.md, section 16). | The cloud's monitoring sees it and shuts the identity out (CLOUD-6). **Decided by the owner on 2026-12-11:** the device protects itself too. With MQTT 3.1.1, a connection the server closes within 10 s of CONNACK, three times in a row, counts as refused, and the device waits the refused delay (`IOTC_EARLY_CLOSE_MS`, `IOTC_EARLY_CLOSES`; `conn.failed` with detail `early_close`). The same covers a malfunction, such as a server that closes the connection for a policy breach. |
| R-18 | A TLS record larger than about 3.5 KB breaks the connection. With PSA's buffer copies on, decrypting a record takes two more blocks of its size from Mbed TLS's pool, one for the ciphertext and one for the plaintext: a 16 KiB record needs 32 KB the pool hasn't. The decryption fails (`PSA_ERROR_INSUFFICIENT_MEMORY`), coreMQTT's receive fails, and the client reconnects, to meet the same record again. R-15's measurements had no large record. An MQTT 5 broker keeps to the device's Maximum Packet Size, but an MQTT 3.1.1 broker, or a forwarder's down message of 16 KiB, sends one. Found by the forwarder's system test of messages at `max_message` (api-design.md, section 21, 21b). | **Retired** on 2026-12-12, by the owner's decision to turn the copies off in every build (`MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS`; section 5). The memory tests now send a full 16 KiB record, too large for the client's buffer, and check that it is dropped on the same connection. With it, the pool's peak with headers is 31,572 B on QEMU's Cortex-M4 and 35,476 B on Linux, within the 38 KiB pool. A build with TF-M must turn the copies back on and size the pool for two more records. |
| R-19 | During a reconnect the network stack can hold two sockets. When the client gives a connection up because the other end is silent, the platform layer lets the old socket finish for up to 2 s (`CLOSE_LINGER_MS`), and the client often connects again within that time. FreeRTOS's heap then peaks one socket higher: 16,696 B in place of 10,264 B (MEM-6). Found by MEM-4's 1,000 reconnects on 2026-12-12, and first explained by Plus-TCP's keep-alive; a trial on 2026-12-28 showed the cause, the same with that keep-alive and without it (api-design.md, 50.5). | **Accepted by the owner on 2026-12-12:** an integrator's heap allows for a second socket, about 6.3 KiB with the reference configuration (requirements, section 5). MEM-4 checks the heap's peak is at most one socket higher after the reconnects; everything else must be the same. |

## 10. Next steps

Done: PoC-1 and PoC-2, whose results are in sections 5, 6 and 8 and in
[upstream-issues.md](upstream-issues.md); the spike's milestones 1 and 2
(`poc/spike/README.md`), which answered whether the whole path stays free
of blocking calls (EVT-4, R-8), what each piece costs in RAM and code
(MEM-1, MEM-2, MEM-6), and whether restartable ECC bounds the longest step
(it doesn't, D-16); and, on 2026-12-08, the decisions and memory budget
revised from the spike's numbers (D-15, D-16, Q-11, ID-12, R-14, R-15).

### 10.1 Planned work

The first work queue, in order, kept for its reasons. Steps 4 and 5 are
left, and wait for the boards. What is open today, in one list:
[api-design.md](api-design.md), section 10.1.

1. ~~**Release the harness's IDevID support.**~~ Done on 2026-12-08:
   tiny-test-harness 0.4.0 has IDevIDs (TLS-9) and a token set up as a
   factory leaves it (`SoftToken.provision_idevid()`, TLS-10). The client's
   tests use both, pinned to v0.4.0 (the proofs of concept stay on v0.3.0).
2. ~~**Build the client on Linux:**~~ Done on 2026-12-09 (api-design.md,
   sections 12 to 16): the core, the Linux PAL and the reference
   application, with the default Mbed TLS configuration (D-15). Planned
   first in [client-plan.md](client-plan.md): authorization, the topic
   layout and registration. The public API and modules are designed in
   [api-design.md](api-design.md), whose section 10 orders the work. It
   includes:
   - the certificate fit check at start (ID-12, R-13);
   - a fatal alert while waiting for CONNACK reported as a refused
     certificate, with the alert's description (spike, finding 2);
   - the smallest Mbed TLS pool that passes the system tests and MEM-4's
     reconnects (R-15);
   - MEM-2 measured as the core grows (R-11): since 2026-12-22 against
     its 32 KiB budget, by `scripts/check.sh`'s step `size`.
3. ~~**The FreeRTOS PAL in QEMU,**~~ Done on 2026-12-09 (api-design.md,
   section 17): with its PKCS#11 software token on PSA (Q-2), and name
   lookup in the loop with `FreeRTOS_gethostbyname_a()` (the spike's
   firmware takes IPv4 addresses only). The reference firmware passes
   the harness suites in QEMU, and step 7e measured the device's
   figures: MEM-1, MEM-2, MEM-4, MEM-5 and MEM-6.
4. **Choose and order the hardware reference devices** (section 7) when the
   QEMU build passes the harness suites. Then add serial logs and hardware
   control to the harness (requirements, section 8). Proposed on
   2026-12-09: a Raspberry Pi 5 with a TPM 2.0 module and a NUCLEO-C5A3ZG,
   tested by a self-hosted GitHub Actions runner on the Pi
   (section 10.3).
5. **Measure on the reference devices:** the longest step (EVT-4, R-8),
   and that their IDevID and CA certificates fit the 2 KiB send buffer
   (R-13).
6. ~~**Design the forwarding module**~~ (section 11; requirements, section
   4.11), proposed on 2026-12-10 while the hardware is on its way:
   review the design, run PoC-3 (requirements, section 6), compare with
   the alternatives (Q-12), and let the owner decide whether to build
   it. Done on 2026-12-11: the owner decided to build it.
7. ~~**Plan the forwarding module's implementation,**~~ as api-design.md
   plans the client's. Done, and built: api-design.md,
   section 18, with the owner's decisions there, on 2026-12-11. It
   needed: its API and configuration, the open points of section 11, and
   the order. What it needs first:
   - from the client, the API gaps of section 11.7: MQTT 5 properties,
     retain handling, and the server's Receive Maximum;
   - from the Linux PAL, the hook for one more descriptor in its wait;
   - for the local leg, our own on coreMQTT (section 11.2): the down
     direction and the MQTT 3.1.1 build.

### 10.2 Postponed

Postponed by the owner, who plans when to take each up. None blocks the
planned work above; each says what the owner needs to do, and what waits
for it.

| Item | Postponed | What the owner needs to do | What waits for it |
|---|---|---|---|
| **Spike milestone 3, against AWS IoT Core** with JITR. | 2026-12-07 | Provide a test account with JITR set up for a test manufacturer's CA (CLOUD-5). | Which certificates the IDevID chain needs (ID-6); smaller TLS records and what they save (R-3, TLS-9, MEM-1's 32 KiB); whether AWS IoT Core presents an RSA chain, which D-15 can't verify (R-14). The client's cloud tests. |

### 10.3 The hardware test bench

Planned for step 4 of section 10.1, from the owner's discussion on
2026-12-09. The aim: GitHub Actions builds, flashes and tests the hardware
reference devices on every run, with no one at the bench.

**Devices,** as in requirements.md, section 7; proposed until the owner
orders them:

| Device | Role | Key store | Notes |
|---|---|---|---|
| Raspberry Pi 5, 1 GB | Embedded Linux (aarch64), and the bench's runner | TPM 2.0 module on the GPIO header (SPI, such as Infineon SLB 9672), through tpm2-pkcs11 | Needs the 27 W USB-C supply and the Active Cooler. The module must list Pi 5 support; it is enabled with `dtoverlay=tpm-slb9670`. |
| NUCLEO-C5A3ZG (STM32C5A3, Cortex-M33 at 144 MHz, 1 MB flash, 256 KB RAM) | FreeRTOS + FreeRTOS-Plus-TCP on real hardware | The PKCS#11 software token on PSA, as in QEMU | Wired 10/100 Ethernet (RMII), so the stack and PAL are the ones QEMU tests. On-board ST-LINK for flashing, reset and the serial log. No secure element: a secure element stays for a later board (R-5). |

Why these: the Pi with a TPM is requirements' second device. The Nucleo
replaces the B-U585I-IOT02A as the first FreeRTOS board. Its wired Ethernet
uses the stack QEMU already tests, where the B-U585I-IOT02A's Wi-Fi module
would need a second network path first. Considered and not taken: the
Arduino UNO Q, which has no TPM or secure element and whose STM32U585 runs
Zephyr with no network of its own.

**Runner.** A self-hosted GitHub Actions runner on the Pi 5 (Linux arm64),
labelled `hw-bench`, running as its own user without sudo. Its jobs join
the `check` workflow (`.github/workflows/check.yml`), which already runs
`scripts/check.sh` on GitHub's own runners: builds, unit tests, static
analysis, the system tests and the firmware tests in QEMU.

- **The Pi's own tests:** the job builds the client on the Pi and runs the
  Linux system tests against the TPM. A fixture writes the IDevID into the
  TPM's token, as the SoftHSM2 fixtures do, so the token needs setting up
  only once. Nothing is installed between runs.
- **Driving the Nucleo** over its USB cable:
  - **Flashing and reset:** probe-rs through the ST-LINK, with no
    buttons. Checked on 2026-12-11: probe-rs has the STM32C5 family,
    the board's STM32C5A3ZGT6 included, since 2026-09-21 (its pull
    request 4015), but not yet in a release (0.32.0 is from 2026-07-22),
    so the bench builds it from a pinned commit (`cargo install --git
    https://github.com/probe-rs/probe-rs --rev <commit> probe-rs-tools
    --locked`). Its open issue 4832, a failed connection to an STM32C5,
    is with the Raspberry Pi Debug Probe, not an ST-LINK. OpenOCD isn't
    ready: of ST's patches only the generic `stldr` flash loader is
    merged (Gerrit 9697); the STM32C5 target file and flash driver are
    still in review (9699, 10013).
  - **Serial log:** the ST-LINK's virtual COM port, found by its serial
    number. [`tests/firmware/serial_run.py`](../tests/firmware/serial_run.py),
    the runner `qemu_run.py` is for QEMU, flashes and resets with
    probe-rs, decodes the same compact log, and stops the firmware with
    the same newline on the console. Its tests run it on a
    pseudo-terminal with a fake probe-rs.
  - **The DUT file,** [`boards/nucleo-c5a3zg/dut.toml`](../boards/nucleo-c5a3zg/dut.toml),
    is a `process`, as QEMU's is, running `serial_run.py`. The harness
    reads a compact log on a `board` DUT's port since 0.9.0, but a
    `board` DUT has no exit code to wait for, so the owner kept the
    `process` DUT. Power cycling through uhubctl, which needs a `board`
    DUT, is then the runner's to do, if the bench needs it. The bench names its probe and port
    in its environment (`PROBE_RS_PROBE`, `IOTC_BENCH_PORT`).
  - **The exit code:** the board's `board_exit()` prints `board: exit N`
    on the console, where QEMU's uses semihosting, and the runner exits
    with N. So the tests that need `exit` run on the board too.
  - **Flash wear: the settings and token areas are in RAM** (the owner,
    2026-12-27). The runner writes them after the firmware and before the
    reset, at every start. The board port keeps 8 KB at the top of RAM for
    them, 4 KB each, which the start-up code doesn't clear: the largest so
    far are 780 B of settings and 996 B of token.
    - **Why:** nearly every start has new settings, and every test a new
      token. In a run of the firmware tests on one board, with 199 starts,
      the settings would be written to flash about 160 times and the token
      71 times. At 10,000 cycles a page (the STM32C5A3's datasheet, table
      42), the settings' page would last about 60 runs.
    - **Not chosen: the seed apart from the settings.** The time, ports and
      each test's own settings change too, so at least 120 writes would
      remain. The board needs no seed: it has a random number generator.
      Its data flash (EDATA) has the same 10,000 cycles.
    - **To check on the board first:** that a reset keeps the RAM. An option
      byte, SRAM2_RST, can make it erase it (ST's AN6308).
    - **The firmware itself** hardly wears the flash: the runner writes an
      image for flash only if the flash doesn't have it yet, and in pytest's
      order that is 6 times in a run, for four firmwares.
  - **Still QEMU's:** the area addresses (`tests/firmware/area.py`) and
    the reference firmware's network (10.0.2.15, with the gateway and
    DNS server at 10.0.2.2). The board port sets the board's.
  - **Tests that can't run on the board as they are:** those whose flash is
    a file on the host, which the firmware opens through semihosting
    (`flash_file`, `chip_file`). They are all of the boot loader's, the
    update's, the reconciliation's, the monitor's and the restart's tests,
    those of the health report that register, and one each in `test_ref.py`
    and `test_memory.py`. They say so with
    `needs("host-flash")`, a capability that only QEMU's DUT file has, and
    are skipped on the board. So are those that pull the network cable or
    count the packets, `needs("cable")`: QEMU does both
    (`tests/firmware/lan.py`). Left to do: one by one, the board's own flash
    in place of the file where that shows something new. The power cuts at
    a chosen flash operation stay QEMU's.
  - **The container:** `scripts/podman.sh` passes no USB device and no
    network of the bench's into it, and the image has neither probe-rs nor
    uhubctl. Decide whether the bench's tests run in it, with these added,
    or on the Pi itself.
  - **Settings and token areas:** written by the runner at their fixed
    addresses in RAM. The tests already flash them with `flash(area, address)`,
    which for QEMU becomes a `-device loader`.
  - **Network:** the Nucleo's Ethernet goes to the Pi through a USB
    Ethernet adapter, or a small switch, on a link of their own. The test
    broker and DNS server run on the Pi, as the QEMU tests run them on the
    host.
- **Harness work** (requirements, section 8; harness LOG-1, DEV-4 to
  DEV-6): built. The firmware tests take the DUT from a `[dut]` file,
  QEMU's by default (`boards/mps2-an386/dut.toml`). The Nucleo has its
  own, `boards/nucleo-c5a3zg/dut.toml`, run by `serial_run.py` (above).
  Tests that need a capability, such as the firmware's exit code
  (`exit`), say so with `needs`.

**Recovery without a person:**

| Failure | Recovery |
|---|---|
| The Nucleo's firmware hangs | Reset or reflash through the ST-LINK, which works with the core stopped (connect under reset). |
| The ST-LINK or the USB Ethernet adapter stops answering | A USB hub with per-port power switching, driven by `uhubctl`, power-cycles it. |
| The Pi hangs | The Pi 5's hardware watchdog restarts it, and the runner starts as a service. A network-controlled power plug is the last resort. |

The tests never set the STM32's read protection (RDP) or TrustZone
(TZEN) option bytes: those can lock the chip so that only a person can
recover it.

**Security.** The repository is public, so a job started by a pull
request could run a fork's code on the Pi, inside the owner's network.
So:

- the `hw-bench` jobs run only on pushes to main, on a schedule, or when
  started by hand (`workflow_dispatch`), never on `pull_request`;
- workflows from outside contributors need approval;
- the bench has a network segment of its own.

The bench is level 5 of the test strategy
([test-strategy.md](test-strategy.md)): it runs what only hardware shows,
and a merge doesn't wait for it.

**What remains manual:** the first setup (OS, runner, wiring, the TPM's
token), and a Pi that neither its watchdog nor the power plug brings back.

**Also to buy:** a USB Ethernet adapter or a small switch, and a USB hub
with per-port power switching. A network-controlled power plug is
optional.

### 10.4 Work that needs no hardware

Listed on 2026-12-11, while the hardware waits for the owner. None blocks
section 10.1; the owner picks what to take up, and in what order.

| Item | What it is | Needs |
|---|---|---|
| **The STM32C5 build, without running it** | The Nucleo's board port as far as it compiles: ST's STM32C5 drivers, startup, linker script and clocks, its size measured. The Ethernet driver and anything only the chip shows wait for the board. | Little can be checked before the board comes. |
| **CLOUD-3:** an Azure IoT Hub profile | Its user name format and topic rules, with X.509. Postponed by the owner on 2026-12-22 until IoT Hub's MQTT v5 connection profile is generally available (cloud-interop.md, question 9). | Tests against Azure, or the owner's acceptance of a profile tested only offline. |
| **CFG-6:** configuration kept across a restart | A storage interface in the PAL; a stored domain checked like a received one. | Done on Linux (api-design.md, section 19) and FreeRTOS, on QEMU (section 24). The STM32C5's flash driver waits for the Nucleo. |

**Done since:** FWD-13, MQTT 5's content type, payload format and
message expiry in the client's API and through the forwarder, both ways
(api-design.md, section 20), with properties in tiny-test-harness
0.10.0's client. R-17, decided and built: with MQTT 3.1.1, early closes
again and again wait the refused delay. The harness reads a board's
compact log through a decoder (tiny-test-harness 0.9.0), and CONN-8, connecting through an HTTP
CONNECT proxy on Linux. The Nucleo stays a process DUT, through
`serial_run.py`, which the owner chose: a `board` DUT has no exit code to
wait for, and the QEMU tests rely on one.

## 11. The forwarding module

**Decided on 2026-12-11: to be built** (Q-12). The owner's reasons: a
single cloud connection matters to many integrators, the effort is
reasonable, and it keeps dependencies and the attack surface to a minimum
(section 11.10). The requirements are in
[requirements.md](requirements.md), section 4.11 (FWD-1 to FWD-35), and
PoC-3's measurements in [poc/forwarding](../poc/forwarding/README.md).
The open points are marked **Open**, and are settled when the
implementation is planned.

### 11.1 Where it runs

The forwarder is a module (D-18) on the device's one cloud connection,
in the client's loop, on Linux only (FWD-1). It shares the connection with
the application and the other modules (FWD-3), so it doesn't need a second
cloud identity, session or client ID, and registration's gate (REG-8)
applies to it as to everything else (FWD-19).

```mermaid
flowchart LR
    P1[Local program] --> LB[(Local broker)]
    P2[Local program] --> LB
    LB <-->|local leg| F[Forwarder module]
    subgraph Process[One process, one loop]
        F <--> C[iotc client]
        A[Application] <--> C
        R[Registration module] <--> C
    end
    C <-->|mutual TLS, IDevID| Cloud[(Cloud)]
```

It is a library like the rest of the client (Q-4). A small program that
runs the client, registration and the forwarder from a configuration
file is the reference for integrators. It is the first place where a
daemon is justified (Q-4): the forwarder's whole job is to serve other
programs. **Decided on 2026-12-11:** that program is the reference
application, `iotc-ref --forwarder FILE` (api-design.md, section 18.5).

### 11.2 The local leg

The forwarder needs an MQTT client for the local broker. PoC-3 built two
of the options and measured them with the real client on the cloud side,
under the same faults (question 3, findings 28 to 42).

| Option | For | Against |
|---|---|---|
| **A. A second `iotc_t`** | One MQTT stack and one log vocabulary; MQTT 5 and 3.1.1 as for the cloud. | Measured from the code (finding 34): a per-client transport with plain TCP in release builds (a change to TLS-4), an optional identity, a PAL for two clients with Unix sockets, and log events that say which client. Too much change to the constrained client for a feature only Linux needs. Its `MQTT_ProcessLoop()` sends the PUBACK by itself. |
| **B. libmosquitto with its external loop** | Mature and widely deployed; fits our loop (`mosquitto_socket()`, `mosquitto_loop_read()` and the rest); MQTT 5 or 3.1.1 chosen at run time; on every Linux distribution. Measured: all QoS 1 delivered, in order, through stalls (findings 28, 29). | Acknowledges each QoS 1 message itself when it is read. Neither 2.0.21 nor 2.1.x has a manual acknowledgement, and a request for one has been open since 2013 (finding 37). So a crash of the forwarder loses its window: 15 and 16 of 16 measured (finding 36). Debian's build brings OpenSSL, libz and libzstd into the process, about 8 MB of code beside the client's Mbed TLS. A blocking MQTT 5 connect, an exception to EVT-2 (finding 32). A second MQTT stack to follow for security fixes, with its own heap and logs. |
| **C. Our own local leg on coreMQTT's codec** | No new dependency: coreMQTT is in every build. Acknowledges a QoS 1 message only when the cloud has it, so a crash loses nothing (finding 36). Receive Maximum holds the backlog in the broker, so the forwarder never stops reading (finding 38). No I/O of its own: non-blocking, no heap, the client's logs, and tested on bytes alone. Measured: all QoS 1 delivered in every scenario. | Protocol code that is ours to keep correct, on the QoS 1 path. The MQTT 3.1.1 build needs coreMQTT 2.3.1's other codec API, and 3.1.1 has no Receive Maximum (finding 42). Its first version meets fewer faults than libmosquitto has met in the field. |

**Chosen on 2026-12-11 by the owner: C, as the primary candidate.** B
stays the measured fallback, if building C shows costs that PoC-3 didn't.
The owner's reasons:
- it has the smallest footprint in dependencies and attack surface: no
  second MQTT stack and no OpenSSL in the process;
- it suits limited devices best;
- it could be adapted to a high-end FreeRTOS device, if an integrator
  ever needs that. The forwarder stays Linux only (FWD-1), which the owner
  holds to be the right platform for it. But the leg does no I/O and uses
  no heap, so nothing in it ties it to Linux.

**Why not take the dependency.** "How hard would zero dependencies have
been?" is the question this choice must answer, so PoC-3 answered it with
a prototype instead of an estimate:

1. **It was not hard.** The local leg is 301 lines of C, 2.5 KB of
   machine code (`poc/forwarding/leg/local_leg.c`). coreMQTT already
   encodes and decodes every packet it needs: the leg uses 17 of its
   codec functions, which the client already links. What is ours is
   small: which packet is allowed when, keep-alive, Receive Maximum, and
   when to acknowledge. The forwarder around it grew from 360 to 490
   lines, for its own socket and for keeping messages across reconnects.
   With the down direction, the module's local leg should be about 500 to
   550 lines, plus tests.
2. **It does better than the dependency on what the forwarder is for.**
   The forwarder's value is QoS 1 kept through faults. With libmosquitto,
   a message read is a message acknowledged, so the window is lost in a
   crash, and no version of libmosquitto so far can change that. With our own
   leg, the crash window is gone (finding 36). That one difference
   reshapes the stall design (section 11.3).
3. **It is cheaper to secure.** The code that reads from the local
   socket is coreMQTT's codec, which is already fuzzed and proved, and a
   state machine that is ours. Because it has no I/O, the unit tests and
   a fuzz target drive it with byte arrays. 16 unit tests and 6.8 million
   fuzz inputs under ASan and UBSan found nothing (finding 41). With
   libmosquitto, the process would carry another MQTT parser, OpenSSL,
   libz and libzstd, each with its own security fixes to follow.
4. **It keeps the client's rules.** There is no blocking connect, so no
   exception to EVT-2. There is no heap, as MEM-3 asks of the core.
   And the logs stay the client's own.
5. **What it costs, honestly:**
   - the protocol code is ours to maintain, and it is on the path that
     carries QoS 1;
   - libmosquitto's maturity is worth something;
   - it needs the client's MQTT 5 build (decided on 2026-12-11,
     api-design.md, section 18.5).

   The first two are why the leg is built for testing from the start, with
   no I/O, unit tests and a fuzz target, and why B stays the fallback.

**What the module needs from the prototype onwards** (finding 42):
- the down direction: QoS 1 publishes to the local broker, with packet
  IDs, resending with DUP after a reconnect, and reading PUBACK;
- honouring what CONNACK says: Server Keep Alive, and the broker's
  Maximum Packet Size and Receive Maximum;
- the MQTT 5 build only: decided on 2026-12-11 (api-design.md,
  section 18.5);
- tests for a restart of the local broker, and for a keep-alive timeout
  outside the unit tests.

**A hook in the Linux PAL** is needed with any option: one more descriptor
in `pal_wait()`'s `poll()`, with its events given back (section 11.7).

### 11.3 Up: local to cloud

For each message from the local broker:

1. Find its rule (FWD-9). No rule: drop it and count it (`no_rule`).
2. Build the target topic from the template (FWD-6) and check it (FWD-8).
3. Copy topic and payload into one of the forwarder's **slots**, because
   `iotc_publish()` keeps the message by reference until its
   `IOTC_EV_PUBLISHED` event.
4. Publish it to the cloud at the QoS it came with (FWD-11).
5. Free the slot on `IOTC_EV_PUBLISHED`: acknowledged, refused (counted)
   or failed (sent again after the next connection, as below).

**The stall.** The cloud is stalled when `iotc_publish()` says the
client's QoS 1 slots are full (`IOTC_E_FULL`), when the gate is closed
(`IOTC_E_GATED`), when the connection is down, when the device's publish
limit is reached (`IOTC_E_RATE`, MQTT-12), or when the forwarder has used
the profile's publish rate (FWD-18). PoC-3 measured how Mosquitto
behaves in each way the forwarder can stall
([poc/forwarding](../poc/forwarding/README.md)), and the design follows it:

- **The acknowledgement waits for the cloud.** The forwarder sends the
  local PUBACK for a QoS 1 message only when the cloud has acknowledged
  it, or refused it for good. Until then the message keeps its slot. A
  message the cloud didn't take (`IOTC_PUB_FAILED`) is published again
  when the connection is back.
- **The broker holds the backlog.** The local CONNECT sets Receive
  Maximum to the window, so the broker sends at most a window of
  unacknowledged QoS 1 messages and queues the rest for the forwarder
  itself. The forwarder keeps reading all the time: there is no "stop
  reading" to get exactly right (PoC-3, finding 38).
- **QoS 0 never takes a slot.** It has a small pool of buffers of its
  own, as the client keeps a message by reference until it is sent
  (PoC-3, finding 31). It is dropped and counted while the window is
  full or the cloud is away, and for one round trip after, so it doesn't
  spend the cloud's publish rate while QoS 1 messages wait in the broker
  (FWD-16; PoC-3, finding 13). The forwarder reads a few small messages
  at a time, so the client sends between reads and the pool doesn't
  overflow in a steady stream (PoC-3, finding 39).
- **No local disconnect in a long stall** (decided from PoC-3,
  finding 43). With libmosquitto, the forwarder had to stop reading in a
  stall. While it was connected and not reading, Mosquitto counted QoS 0
  for it against `max_queued_messages`, so a burst of QoS 0 could push
  QoS 1 out: 20 MB of QoS 0 beside 50 QoS 1, with a queue of 100, lost 30
  of them (finding 3). That is why the first design disconnected after
  1 s. Our leg keeps reading, and the same flood lost no QoS 1, in four
  runs out of four. Mosquitto dropped QoS 0 instead, which is FWD-16's
  policy. So the forwarder stays connected through any stall: no
  disconnect threshold, and no session check while disconnected.

**The persistent local session.** All of this needs a fixed client ID, no
clean start, and a long session expiry (`clean_session = false` with MQTT
3.1.1). Without it, a restart of the forwarder or a lost local connection
throws away the broker's queue for it. A broker that restarts without its
database loses the session too, subscription included, so the forwarder
subscribes again on every connection where CONNACK says no session is
present (finding 8). The forwarder stays connected through a stall, so it
sees a broker restart as a lost connection, reconnects, and finds the
session gone at once. A forwarder that disconnected in a stall couldn't,
and lost everything published after the restart until its next check
(finding 23): one more reason not to disconnect. A stalled forwarder keeps
its keep-alive going, as it keeps reading (finding 43).

**The broker's limits and settings** (FWD-34). Within the broker's
limits, nothing is lost. Past them, Mosquitto drops new messages for our
session, QoS 1 included, and still acknowledges them to the publisher, so
neither the publisher nor the forwarder is told (finding 2). What survives
a crash of the broker depends on its persistence: with the default
autosave, every 30 minutes, a crash lost the whole queue and the session;
saving on every change kept everything, at the cost of writing the whole
database each time (finding 8). These are the integrator's choices, and
the integrator's guide ([forwarder-guide.md](forwarder-guide.md),
section 4) explains them:

| Setting | Why |
|---|---|
| `persistence true` | The queue survives a restart of the broker. |
| `autosave_interval`, `autosave_on_changes` | How much a broker crash may lose, against how often the broker writes to flash. |
| `max_queued_messages`, `max_queued_bytes` | Sized for the longest stall the product must survive; they also bound the broker's memory. |
| `queue_qos0_messages false` (the default) | With it on, QoS 0 took the queue and 40 of 50 QoS 1 messages were lost (finding 4). |

**What the forwarder can know of the broker's losses** is a hint, not a
count (FWD-21). `$SYS/broker/publish/messages/dropped` is for the whole
broker, and it doesn't count QoS 0 dropped for a disconnected session
(finding 5). The forwarder reports its change during each stall, and a
session that is gone when it reconnects.

**The window.** The forwarder holds at most a window of QoS 1 messages
that it has read and the cloud hasn't acknowledged. None of them is
acknowledged to the local broker yet (FWD-15). So:

- **A crash loses nothing.** The broker sends the unacknowledged messages
  again when the forwarder's session resumes, and the cloud may get up to
  a window of them twice, after newer ones (PoC-3, finding 36).
- **What the forwarder carries.** At most a window of QoS 1 messages per
  round trip to the cloud: 8 slots and a 300 ms round trip carried 27 a
  second (PoC-3, finding 12). The effective window is the smallest of the
  forwarder's slots, the client's QoS 1 slots (`IOTC_QOS1_SLOTS`, 4 by
  default) and the server's Receive Maximum, so the forwarder's build
  sets the client's slots to at least its own (FWD-35).

So a forwarder that must carry a rate R over a round trip T needs a window
of at least R × T. With libmosquitto it could also lose that many QoS 1
messages in a crash. Our own leg holds the acknowledgement back until the
cloud's, which breaks that link (section 11.2, FR-4): a larger window costs
memory and duplicates after a crash, not losses. The integrator's guide
([forwarder-guide.md](forwarder-guide.md), section 5) gives the rule; the diagnostics report the time with
the window full. The number of slots and the largest message set the
forwarder's memory, which is allocated once at start.

**Overload.** When the cloud carries less than is published, the backlog
grows in the local broker until its limits drop messages, whatever the
forwarder does: in PoC-3, every QoS 1 loss was of that kind (finding 11).
The broker's limits (FWD-34) set how long an overload the product
survives.

A failed publish (`IOTC_PUB_FAILED`, such as the session lost with a clean
start) keeps its slot and is published again when the connection is back.
The client's resumed session sends unacknowledged QoS 1 messages again
itself (MQTT-6), once the registration is answered `stored` (REG-8); the forwarder doesn't, so nothing is sent twice by both.

**Head-of-line blocking.** One stalled rule stops every up rule, since
they share the local connection. That keeps the design simple, and every
rule goes to the same cloud connection, so a stall is shared anyway,
except for the rate limit (FR-3).

### 11.4 Down: cloud to local

The cloud connection is never paused (FWD-17): the application and the
other modules read from it too, and coreMQTT sends the cloud's PUBACK when
the forwarder's callback returns. So down, the forwarder:

1. Finds the rule, builds the target, and copies the message into a
   bounded down buffer, which counts in bytes and messages.
2. Publishes it to the local broker, at most the broker's Receive
   Maximum at a time. The message stays in the buffer until the broker's
   PUBACK, and is sent again with DUP if the local connection is lost
   before it.
3. When the buffer is full, drops QoS 0 messages first, then the oldest
   QoS 1 message, each counted.

A QoS 1 message down is safe only as far as the down buffer: the cloud
can't send it again once acknowledged. The local broker runs on the same
host, so it stalls only when it is down or overloaded; then losing messages
is reported, not hidden.

**One cloud subscription,** `c2d/{serial}/fwd/#` (section 11.5), carries
every down rule. It doesn't overlap the exact filters of registration or
the application, so D-19's subscription rework isn't needed first.

### 11.5 Namespaces and rules

**Fixed namespaces** (FWD-7, FWD-27, FWD-29). Each direction has a
namespace on each side, set locally by the integrator:

| Direction | Local | Cloud |
|---|---|---|
| Up | `cloud/out/` (the forwarder reads it) | `d2c/{serial}/fwd/` (the forwarder publishes there) |
| Down | `cloud/in/` (the forwarder publishes there) | `c2d/{serial}/fwd/` (the forwarder reads it) |

The forwarder holds exactly **two subscriptions**, made at start and never
changed: `cloud/out/#` on the local broker and `c2d/{serial}/fwd/#` in the
cloud. Rules only choose and rename inside them. That gives:

- **No loss on a change of rules.** The broker's queue for the
  forwarder's persistent session never depends on the rules, so a change
  while stalled loses nothing (FWD-29).
- **A clear boundary.** Only what a local program publishes under
  `cloud/out/` can leave the device, and the cloud can write only under
  `cloud/in/`. The local broker's access control for the forwarder's user
  says the same (FWD-27). A remote rule `#` reaches only the namespace.
- **No loops.** The two local namespaces don't overlap (FWD-10).
- **No overlap with the client's other subscriptions.**
  `c2d/{serial}/fwd/#` overlaps neither registration's exact filters nor
  the application's, as long as the application keeps out of `fwd/`. So
  the forwarder doesn't need D-19's subscription rework.

The cost: a local program must publish under `cloud/out/` and read under
`cloud/in/`. A program with fixed topic names is moved into the namespace
by the broker, not by the forwarder: Mosquitto remaps topics only in a
bridge, so a bridge to itself, with local and remote prefixes, does it
(to check in PoC-3). The cloud's namespaces put every
forwarded message under `fwd/`, so the cloud can tell them from the
client's own; an integrator who wants them elsewhere moves the namespace,
within `d2c/{serial}/` and `c2d/{serial}/`.

**Rules** (FWD-6 to FWD-9). A rule's `from` and `to` are written below the
namespaces. A message in a namespace that no rule matches is dropped and
counted (`no_rule`), which is how removing a rule shows. The rules are
checked before use: filters and templates well formed, placeholders that
exist in every topic the filter can match, no overlap within a direction,
and targets within the cloud profile's limits. Two filters overlap when
one topic can match both, decided level by level: `+` matches any single
level, `#` any rest, and literal levels must be equal. A refused rule set
names the rules and the reason.

### 11.6 Configuration: a draft

Drafted on 2026-12-11 to see the gaps and the complexity. The forwarder
has two pieces of configuration (FWD-26):

- **The local file**, which only the integrator writes. It holds what
  touches the host's safety, and default rules.
- **The remote domain `fwd`** (FWD-25), which the cloud sends like any
  other configuration domain. It holds the rules. Since step 15 it is a
  reconciled domain (RCN-1; api-design.md, sections 25.6 and 25.7), its
  content the same rules in CBOR.

The file is JSON, and its `fwd` member has the rules' format, which the
remote domain has in CBOR: the rule schema is one, and one set of checks
reads both (FWD-33).

**The local file**, such as `/etc/iotc/forwarder.json`:

```json
{
  "v": 1,
  "local": {
    "broker": "unix:/run/mosquitto/mqtt.sock",
    "client_id": "iotc-forwarder",
    "username": "iotc-forwarder",
    "password_file": "/etc/iotc/forwarder.pass",
    "keep_alive_s": 60,
    "session_expiry_s": 604800
  },
  "namespaces": {
    "local_up": "cloud/out/",
    "local_down": "cloud/in/",
    "cloud_up": "d2c/{serial}/fwd/",
    "cloud_down": "c2d/{serial}/fwd/"
  },
  "memory": {
    "window": 16,
    "down_buffer_kib": 256,
    "max_message_kib": 16
  },
  "limits": {
    "max_rules": 32,
    "publish_per_s": 50,
    "app_reserved_slots": 1
  },
  "diagnostics": {
    "stall_report_ms": 100
  },
  "fwd": {
    "rules": [
      { "name": "telemetry", "dir": "up", "from": "#", "to": "{#}" }
    ]
  }
}
```

Everything has a default except `local.broker`; the defaults are the
values above, except `publish_per_s`, which defaults to the profile's
limit. Its schema is `api/schemas/fwd-local.schema.json`, and the remote
domain's is `api/schemas/fwd-rules.schema.json`. The cloud connection itself (host, token, CA) is the
client's configuration, as for any application.

**The remote domain**, received in a change on `c2d/{serial}/cfg/change`,
its content the CBOR form of:

```json
{
  "rules": [
    { "name": "telemetry", "dir": "up",
      "from": "sensors/+/data", "to": "telemetry/{2}" },
    { "name": "stats", "dir": "up",
      "from": "stats/#", "to": "stats/{#}", "retain": true },
    { "name": "commands", "dir": "down",
      "from": "cmd/#", "to": "actuators/{#}" }
  ]
}
```

With the default namespaces, a local publish to
`cloud/out/sensors/7/data` reaches the cloud as
`d2c/{serial}/fwd/telemetry/7`, and a cloud publish to
`c2d/{serial}/fwd/cmd/valve/open` reaches local programs as
`cloud/in/actuators/valve/open`. An empty `rules` list, or the empty
content a new device starts with, turns forwarding off without touching
the local session. A rule has four required
members and one optional one; the domain has one. The stall settings of
the first draft went with the local disconnect (section 11.3).

**Applying a new version** (FWD-28 to FWD-30): check the whole domain, then
swap the rule table between two messages. No subscription changes.
Messages already in a slot or the down buffer keep the target their old
rule gave them. The counters belong to a rule's name, so a rule whose
target changes keeps its history, and the diagnostics say which version
is in use. After a restart, the cloud's set the PAL kept applies at once
(CFG-6); without storage, nothing is forwarded until the cloud sends
`fwd` again after registration. With the registration module the rules
are the cloud's alone; the local file's are for a product without it
(FWD-31, CFG-10; owner, 2026-12-12).

**Gaps the draft shows**, each **Open** until decided:

1. **Unknown members.** CFG-2 refuses a domain it can't check whole. An
   unknown member could be refused, which is safe but makes a newer
   cloud's domain fail on an older forwarder, or ignored, which lets
   versions mix. Proposed: refuse, and the registration's `config`
   section tells the cloud which format the forwarder reads.
2. **Reading the file again.** Proposed: only at start. A change to the
   file means a restart, which the persistent session survives.
3. **The application's share of the cloud connection** (FR-6).
   `publish_per_s` and `app_reserved_slots` are the proposal: the
   forwarder never uses the last client QoS 1 slot, and stays below its
   own rate.
4. **The forwarder's own statistics.** If it publishes them (section
   11.8), they need a topic outside `d2c/{serial}/fwd/`, such as
   `d2c/{serial}/fwdstat`, so no rule can collide with it.
5. **QoS per rule.** The policy follows the publisher (FWD-11). A rule's
   `max_qos: 0`, to drop low-value data first, is easy to add but isn't
   asked for: left out.
6. **Message properties** (FWD-13) have no setting: the policy is fixed.
7. **Rule order** doesn't matter, as rules can't overlap. Overlap checks
   cost a comparison of every pair, which `max_rules` keeps small.
8. **The size check** (FWD-32): 32 rules of about 150 bytes each are about
   5 KB, within a Linux build's receive buffer.

**The complexity seems reasonable:** the integrator writes one file of
about twenty settings, mostly left at their defaults, and the cloud sends
rules of four or five members. The forwarder's checks are the template
checks, the overlap check and the limits; there is no subscription
management and no state to migrate between versions.

### 11.7 What the client's API needs

- **Properties.** `iotc_msg_t` and `iotc_rx_msg_t` carry no MQTT 5
  properties. Passing content type, payload format indicator and expiry
  (FWD-13) needs optional fields in both, which is a change to the public
  contract first (D-17). Done: `iotc_props_t` (api-design.md, section 20).
- **Retain handling** on `iotc_sub_t`, for the down subscription
  (FWD-12).
- **The connection's limits:** the server's maximum packet is already in
  `IOTC_EV_CONNECTED` (FWD-20). The profile's publish rate comes from the
  cloud profile (CLOUD-2). The server's Receive Maximum isn't reported
  yet; the forwarder needs it to report its effective window (FWD-35).
- **Larger QoS 1 slots** in the forwarder's build: `IOTC_QOS1_SLOTS` is
  already a build setting (FWD-35). The forwarder refuses to start with a
  window larger than them: with 4 slots and a window of 16, PoC-3 lost
  798 of 2000 messages (finding 30).
- **A hook in the Linux PAL** for one more descriptor in `pal_wait()`'s
  `poll()`, with its events given back: the local leg's socket
  (section 11.2). PoC-3's prototype waits itself, with the PAL's fields
  and `resolver.h`.
- **Not needed:** D-19's subscription rework, as the forwarder holds one
  fixed subscription (section 11.5).

### 11.8 Diagnostics

Diagnostics are the module's main value over a plain bridge (FWD-21,
FWD-22). Each is a log event in the log contract (LOG-2), so the system
tests can check them, and a counter the application can read:

- for each rule: forwarded, and dropped by reason;
- each stall's start and end, with its cause (slots full, gated,
  disconnected, rate) and its length, for stalls longer than 100 ms by
  default: the window fills for a few milliseconds many times a second
  even without a stall (PoC-3, finding 14);
- the time with the window full, which says the window is too small for
  the rate;
- the peak of the slots in use and of the down buffer;
- the time from local receipt to the cloud's PUBACK: the latest, the
  longest, and a coarse histogram;
- the local connection's state, separate from the cloud's, with its
  reconnects;
- the local broker's losses, as a hint: a session gone when the
  forwarder reconnects (section 11.3). Brokers' drop counters aren't
  standard, so the forwarder doesn't read them.

**Open:** whether the forwarder publishes a summary to the cloud itself,
such as `d2c/{serial}/fwdstat` every few minutes, or leaves that to the
application.

### 11.9 Duplicates and order

- A QoS 1 message may arrive twice at the cloud, as with any QoS 1 sender:
  after a lost PUBACK, the resumed session sends it again (MQTT-6).
- Up, messages from one local publisher on one rule keep their order,
  since the forwarder reads in order and publishes in order on one
  connection. A message that failed and is sent again after a reconnect
  can arrive after newer ones; PoC-3 measures how often.
- Drops of QoS 0 messages are gaps, not reordering.

### 11.10 The alternatives and the criteria

The comparison (Q-12) rests on PoC-3's measurements. Mosquitto's bridge
was measured against a model of the forwarder, under the same faults and
with the same settings (PoC-3, questions 4 and 5). The other
alternatives are judged from their documentation; "to check" marks what
nobody has looked at yet.

| Criterion | This module | Mosquitto's bridge | Another edge broker's bridge (such as NanoMQ) | AWS IoT Greengrass |
|---|---|---|---|---|
| The IDevID's key in PKCS#11 | Yes, by design (ID-1) | **Yes, measured,** through OpenSSL 3's pkcs11-provider, but: its key cache must be off, or the bridge can't sign on a reconnect; Mosquitto then crashes on exit with SoftHSM2 (after saving its database); the token's PIN goes in OpenSSL's configuration (findings 15, 17, 18) | To check | Its own identity and stack, AWS only |
| One connection with the device's identity | Shares the client's connection with the application and registration | Its own connection with the same client ID, so the client can't be connected at the same time (R-17): everything goes through the local broker (finding 19) | To check | Its own connection |
| Registration's gate (REG-8) | Yes | No: forwards as soon as it connects | No | Its own provisioning |
| The profile's limits, such as publish rate | Yes (FWD-18) | No publish rate limit | To check | Yes, for AWS |
| Cloud policy | Publishes only to its namespace | Publishes its state to `$SYS/...` and sends UNSUBSCRIBE by default, which a policy refuses: both must be turned off (finding 16) | To check | n/a |
| QoS 1 through stalls and outages | All kept within the broker's queue, measured | All kept within the broker's queue, measured; **quicker after an outage** (median 3.5 s against 9.5 s) (findings 20, 25) | Some keep an offline cache on disk: to check | Spooler with limits: to check |
| A crash of the forwarding component | Loses nothing: the local leg acknowledges only what the cloud has; up to a window sent twice (finding 36). On libmosquitto it lost its window (findings 22, 36) | It is the broker's crash: lost the whole backlog, about 1000, with the default autosave | To check | To check |
| A crash of the local broker | Loses the backlog before the crash, like the bridge, if it checks its session while disconnected (finding 23) | Loses the backlog before the crash; its subscription is back at once | To check | n/a |
| Order after a broker restart | Kept | 140 of the backlog out of order (finding 24) | To check | To check |
| QoS 0 in a stall | Dropped and counted, so it can't crowd QoS 1 (FWD-16) | Keeps sending into the stalled connection; likely crowds QoS 1 out of the queue once the socket is full: to measure (finding 26) | To check | To check |
| Topic rewriting | Templates with levels, inside fixed namespaces | Prefixes only (`topic` with local and remote prefix) | Usually prefixes or a rule engine | Mapping by topic filter |
| Remote configuration | Yes (FWD-25) | No: the broker's configuration file, changed on the device | To check | Through AWS |
| Diagnostics | Per rule, stalls, latency (section 11.8) | Connection state on a notification topic, and `$SYS` | To check | CloudWatch, AWS only |
| Size and dependencies | The client and the module: no new library (section 11.2) | Nothing beyond the broker the device already runs, plus pkcs11-provider | A second broker, or a replacement for Mosquitto | Java runtime and a large footprint |
| Maintenance | Ours | Upstream's | Upstream's | AWS's |
| Cloud lock-in | None | None | None | AWS |

**What the measurements show.** On delivery the bridge is as good as
the forwarder, and in places better. It is quicker after an outage, and
its subscription needs no checking after a broker restart. The
forwarder's crash costs far less than the bridge's, and it keeps the
order, but those are second-order. So the case for building the module
**doesn't rest on delivery.** It rests on what the bridge can't do:
- hold the device's messages until registration is acknowledged;
- stay within the cloud's rate limit;
- report per rule, per stall and per message what happened;
- take its rules from the cloud, within the integrator's limits;
- share one connection with the client, instead of replacing it;
- use the token's key without workarounds.

PoC-3's question 3 measured the local leg's cost both ways: libmosquitto,
with OpenSSL in the process, and our own leg on coreMQTT's codec, with no
new dependency. The owner chose our own leg (section 11.2).

**Decided on 2026-12-11** (Q-12): build the module. A single cloud
connection matters to many integrators, the effort is reasonable, and it
keeps dependencies and the attack surface to a minimum. The cloud's TLS
stays the client's Mbed TLS with the key in the token. The bridge would
face the network with OpenSSL and pkcs11-provider. With our own local leg
(section 11.2), the module adds no library at all.

### 11.11 Open risks

| ID | Risk | What we do |
|---|---|---|
| FR-1 | The local broker drops QoS 1 messages past its limits, or in a crash between autosaves, and still acknowledges them to the publisher, so the loss shows only as a hint (PoC-3, findings 2, 5 and 8). | The integrator's guide sets the broker (FWD-34); the forwarder reports the hints (FWD-21). QoS 0 crowding QoS 1 out, measured in PoC-3 for a forwarder that stops reading, doesn't happen to our leg, which keeps reading (finding 43). |
| FR-2 | Stalls that hover around the disconnect threshold make the forwarder reconnect to the local broker again and again. | **Retired** on 2026-12-11: a reconnect costs about 1 ms and no messages, even at 36 a minute (PoC-3, finding 10). |
| FR-3 | Head-of-line blocking: one stall stops every up rule (section 11.3). | Accepted in the first design: every rule goes to the same cloud connection, so a stall is shared anyway, except for the rate limit. |
| FR-4 | The crash window loses up to the window of QoS 1 messages, and the window must be at least the forwarded rate times the cloud's round trip (section 11.3). | **Retired** on 2026-12-11: our own local leg acknowledges only what the cloud has, so a crash loses nothing and sends up to a window twice (PoC-3, finding 36). libmosquitto, the fallback, has no manual acknowledgement in 2.0 or 2.1 (finding 37). |
| FR-5 | The cloud refuses a second session for the same identity, which the bridge alternative would need. | Affects only the comparison: the module shares the client's connection. |
| FR-6 | The forwarder's traffic starves the application's publishes of the client's QoS 1 slots or of the profile's publish rate. | Proposed: the forwarder leaves `app_reserved_slots` free and stays within its own `publish_per_s` (section 11.6, gap 3). |
| FR-7 | A remote rule set reads local topics that should stay on the device. | **Retired** on 2026-12-11: rules reach only the local namespaces, and the broker's access control says the same (section 11.5). |
| FR-8 | Unsubscribing from a local filter during a stall throws away what the broker queued for it. | **Retired** on 2026-12-11: a change of rules changes no subscription (section 11.5). |
| FR-9 | A local broker that restarts without its state, while the forwarder is disconnected for a stall, queues nothing for the forwarder until its next session check. | **Retired** on 2026-12-11: the forwarder no longer disconnects in a stall, so it sees a restart at once (section 11.3; PoC-3, finding 43). |
| FR-10 | OpenSSL in the forwarder's process, through Debian's libmosquitto, beside the client's Mbed TLS: about 7 MB of code, and a second TLS library to keep up to date. | **Retired** on 2026-12-11: the local leg is our own, on coreMQTT, with no new library (section 11.2). It comes back only with the fallback. |
| FR-11 | Our own local leg is new protocol code on the path that carries QoS 1, and has met fewer faults than libmosquitto. | Built for testing from the start: no I/O, unit tests on bytes, a fuzz target (SEC-1), and the system tests with the faults PoC-3 used. libmosquitto stays the measured fallback (section 11.2). The fuzz target has already found one fault, in step 8c (api-design section 18.4). |
| FR-12 | The device's publish limit (MQTT-12) is one for all topics. On a large Linux device that forwards for many machines, with complex traffic, a chatty topic can hold up the important ones, and a limit set too low makes a backlog that never ends. | Open. No default fits such a device, so the forwarder doesn't start until the limit is set (FWD-36). The integrator sets it with great care, from measured traffic ([forwarder-guide.md](forwarder-guide.md), section 5). Limits or priorities for each rule are an idea (api-design.md, 54.5). |
