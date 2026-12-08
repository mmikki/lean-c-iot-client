# Spike: the whole path

Status, 2026-12-07: **milestones 1 and 2 of 3 done**: TLS in the event loop
and name resolution, on Linux against Mosquitto through tiny-test-harness's
MQTT proxy; the code and RAM of each piece for a Cortex-M4; and the same
client on FreeRTOS in QEMU, where it now fits MEM-1.

The spike joins PoC-1 and PoC-2 with the smallest possible code
([requirements.md](../../docs/requirements.md), section 6). It runs:
- PoC-2's MQTT state machine (coreMQTT 5.0.2, MQTT 5);
- over Mbed TLS 4.1.2 (the 4.1 LTS, D-4);
- with the IEEE 802.1AR IDevID's key in a SoftHSM2 token, behind PoC-1's
  PSA driver;
- with backoffAlgorithm 1.4.2 for the reconnect delays;
- with c-ares for name resolution on Linux (D-13).

| Milestone | Questions | State |
|---|---|---|
| 1. TLS in the event loop | 1: does the whole path stay free of blocking calls (EVT-4), and how long are the steps that can't be split (R-8)? | **Done** |
| 2. Name resolution and size | c-ares in the loop (EVT-5, D-13). 2: RAM and code of each piece, with a trimmed Mbed TLS (MEM-1, MEM-2, R-11) | **Done** |
| 3. AWS IoT Core | 3: smaller TLS records (R-3). 4: JITR with an IDevID, and which certificates to send (ID-6) | Postponed (owner, 2026-12-07): needs a test account from the owner |

## Results

**Question 1: nothing waits** (milestone 1). The TLS handshake is one more
state of the connection, stepped one Mbed TLS handshake state per loop
step:
- 16 steps for TLS 1.2, 14 for TLS 1.3;
- the handshake takes about 10 ms on x86-64.

No step reads or writes more than the socket allows now. The longest step,
in every test, is the one that parses and verifies the server's
certificate chain (`MBEDTLS_SSL_SERVER_CERTIFICATE`): 1.5 to 4.7 ms on
x86-64. The ECDSA signature in the token takes 0.13 to 0.27 ms in
SoftHSM2. On a Cortex-M4 the chain check will take hundreds of
milliseconds (R-8). Restartable ECC can split it, with TLS 1.2 only, but
then ECDHE, which isn't split, is the longest step: about a fifth shorter
in QEMU (finding 14).

PoC-2's session handling works over TLS unchanged (MQTT-6), and so does
keep-alive. A server the device doesn't trust is refused on the
certificate (TLS-4). The client then backs off with full-jitter delays
that grow up to 4 s (CONN-3).

**Name resolution: c-ares runs in the loop without a thread** (milestone 2,
EVT-5):
- its socket joins the loop's `poll()` set, and its next timeout the loop's
  deadline;
- a DNS server that doesn't answer delays nothing else: with two tries of
  200 ms, the loop ran only 6 steps in the 660 ms before c-ares gave up;
- an unknown name backs off like any other failure;
- every attempt looks the name up again, and c-ares answers from its cache
  while the answer's TTL lasts.

c-ares costs little RAM when idle (2.9 KB), but takes a 128 KiB buffer for
the length of each lookup (finding 5).

**Question 2: with the trimmed configuration the client fits MEM-2 and
MEM-1** (milestone 2). On a Cortex-M4 at `-Os`:

| | Flash | Limit (MEM-2) |
|---|---|---|
| The core: state machine, TLS transport and identity, token bridge | 5.9 KB | |
| coreMQTT 5.0.2 and backoffAlgorithm | 13.9 KB | |
| **Core, coreMQTT and backoff** | **19.9 KB** | 24 KiB (24,576) |
| Mbed TLS 4.1.2, trimmed (`config/trim`) | 75.0 KB | |
| **All of the client** | **95.2 KB** | 96 KiB (98,304) |
| The same with TLS 1.2 only | 83.4 KB | |
| The same with restartable ECC (finding 14), TLS 1.2 only / both versions | 88.3 / 100.1 KB | |
| The same with Mbed TLS's default configuration | 324.8 KB | |

R-11 is retired: the core and its PAL glue are 5.8 KB, well within the
10 KB that MQTT 5 left. The C library adds 14.3 KB that depends on the
platform; it isn't counted above (finding 9).

RAM, for one connection with TLS 1.3 and 16 KiB records, measured on the
spike's own client running on FreeRTOS in QEMU (Cortex-M3; `freertos/`):

| | Bytes, first | Bytes, now | |
|---|---|---|---|
| The client's state (`client_t`), static | 12,544 | 5,400 | also the Cortex-M4 build's figure |
| Mbed TLS's static data | 624 | 624 | Cortex-M4 build |
| Mbed TLS's heap, peak | 35,136 | 30,049 | counted by `heap.c` |
| The client task's stack, used | 2,792 | 2,828 | FreeRTOS's high-water mark, with logging |
| **The client (MEM-1)** | **51,096** | **38,901** | MEM-1: 48 KiB (49,152) |
| The network stack, FreeRTOS-Plus-TCP (MEM-6) | | 11,917 | static 2,583 (the linker map) and dynamic 9,334 (`rtos_heap.c`) |
| **The client plus the network stack** | | **50,818** | |

"First" is the client as milestone 2 left it; "now" is with three savings
(finding 7). A fourth, where the security architecture allows it, would
save 1.9 KB more (finding 10). The estimate from PoC-1's firmware had been
57,788 bytes: its blocking client used 8.4 KB of stack. The network stack
is budgeted apart from MEM-1 but reported beside it (MEM-6): about 12 KB
in its small configuration, against 99 KB in PoC-1's (finding 13).

## How it works

```
loop (main.c): poll(sockets, next deadline) ──> client_step(now_ms, what poll() saw)
                                                   │
state machine (client.c):                          ▼
  Idle ─> Resolving ─> TcpConnecting ─> TlsHandshake ─> MqttConnecting ─> Connected ─> Backoff ─> ...
             │                              │                │
  resolver.c: c-ares, its sockets           │                │
  and timeouts in the loop                  │                │
  transport.c:                              │ one mbedtls_ssl_handshake_step()
                                            │ per loop step; WANT_READ/WANT_WRITE: wait in poll()
  mqtt_conn.c (PoC-2):                                       │ CONNECT, CONNACK over steps,
                                                             │ MQTT_Connect() on the replay
  identity.c:   the token (p11.c) ─> PSA ─> Mbed TLS sees a key ID, never the key
```

- **Name resolution** (`resolver.c`, the Linux PAL's part). Each connection
  attempt starts in the resolving state:
  - a host that is an IPv4 address needs no lookup;
  - otherwise `ares_getaddrinfo()` asks for an IPv4 address;
  - c-ares reports its sockets through its socket-state callback, and
    `client_poll_fds()` adds them to the loop's `poll()` set;
  - what `poll()` reports goes back through `ares_process_fds()`, which also
    runs c-ares's timeouts; `ares_timeout()` sets the loop's next deadline;
  - the answer arrives in a callback inside that call.

  With `--dns-server`, the client uses its own servers and DNS only, not
  the hosts file: for devices whose DNS setup is strictly controlled.
  Without it, c-ares uses the system's configuration. On FreeRTOS the
  TCP/IP stack's lookup takes this part's place.
- **The handshake as steps.** `transport_handshake_step()` calls
  `mbedtls_ssl_handshake_step()` once:
  - when it completes a state, the loop runs again at once;
  - on `WANT_READ` or `WANT_WRITE` the loop waits in `poll()` for the socket;
  - the handshake has a 10 s limit, which holds either way, so a server that
    trickles data can't keep it going.
- **Records `poll()` can't see.** Mbed TLS may already hold the rest of a
  record, or a whole next record, that it read from the socket earlier.
  After each read the step checks `mbedtls_ssl_get_bytes_avail()` and
  `mbedtls_ssl_check_pending()`, and runs again without waiting if either
  has data.
- **Sending** (PoC-2's rule): coreMQTT's `send` and `writev` take a whole
  packet into the 2 KiB queue, or return -1, never 0. The step writes the
  queue with `mbedtls_ssl_write()` as far as the socket allows.
  `WANT_WRITE` makes the loop wait for `POLLOUT`.
- **The identity** (`identity.c`), opened once at start, in PoC-1's order:
  1. the token: log in, and find the key, the IDevID and its CA;
  2. `psa_crypto_init()`;
  3. parse the certificates, in place (finding 8);
  4. wrap the token's key ID with `mbedtls_pk_wrap_psa()`.

  The device sends its IDevID and the IDevID CA (ID-6).
- **Reconnecting.** `mbedtls_ssl_session_reset()` before each new
  connection, and `TCP_NODELAY` (PoC-1, finding 4). backoffAlgorithm takes
  its random numbers from `psa_generate_random()`. Only a CONNACK resets the
  backoff, not a completed handshake (finding 2).
- **Measuring the heap.** `heap.c` gives Mbed TLS a counting `calloc` and
  `free` (`MBEDTLS_PLATFORM_MEMORY`), and `resolver.c` does the same for
  c-ares. The client logs what each holds and its peaks.
- **On FreeRTOS** (`freertos/`, QEMU's mps2-an385, a Cortex-M3). The
  portable code in `src/` builds unchanged; only the platform differs:
  - `fw_main.c` runs `main.c`'s loop in one task, for a set time, then
    stops the client and logs its stack and heap;
  - `sockets.c` gives the POSIX calls the code makes, and `poll()`, on
    FreeRTOS-Plus-TCP, with non-blocking sockets and `FreeRTOS_select()`
    (finding 11). The declarations are `size/include`'s;
  - `resolver.c` takes IPv4 addresses only, for now;
  - the token is PoC-1's stub on PSA (`psa_token.c`, a copy), with its
    objects from a configuration blob that QEMU loads, because the board
    has no secure storage;
  - `fw_platform.c`: a test-only entropy source seeded from the blob, the
    clock, newlib's malloc lock, and exit through semihosting.

  Mbed TLS is built with `size/config`'s bare-metal configurations, without
  threading (one task) and without wall-clock time, so certificates'
  dates aren't checked here.

## The Mbed TLS configurations

Each directory under `config/` holds the two user files for Mbed TLS and
TF-PSA-Crypto:

- `config/default`: Mbed TLS's defaults, with what the spike needs (no
  session tickets, built-in keys for the token's key). For comparison.
- `config/trim`: a TLS 1.2 and 1.3 client with ECDHE-ECDSA on P-256,
  AES-128-GCM and SHA-256, and nothing else:
  - one cipher suite for each version;
  - a 16 KiB receive buffer (MEM-1, until R-3 is known) and a 2 KiB send
    buffer, which the client's Certificate message must fit (finding 7);
  - AES tables in flash, not RAM;
  - PSA still copies callers' buffers, the safe default (finding 10);
  - no RSA, DHE, PSK, DTLS, server code, X.509 writing, session tickets,
    error strings or self-tests.
- `config/trim-restartable`: `trim` with restartable ECC
  (`MBEDTLS_ECP_RESTARTABLE`; finding 14). The client's `--ecc-max-ops`
  (tag 15 in the firmware's blob) sets the limit per step.

The size build (`size/`) adds what a board without POSIX lacks: no
sockets, files or OS entropy source, and the platform's clock.
`size/config/trim-tls12` is `trim` without TLS 1.3, for R-4, and
`size/config/trim-tls12-restartable` that with restartable ECC. The firmware
(`freertos/config`) uses the size build's configurations, without
wall-clock time.

## Running it

Everything runs in a container (`Containerfile`: Debian trixie, GCC,
`arm-none-eabi-gcc`, QEMU, SoftHSM2, OpenSC, Mosquitto, c-ares 1.34.9,
tiny-test-harness 0.3.0):

```sh
scripts/podman.sh scripts/build.sh                 # fetch, patch Mbed TLS, build default, trim, trim-restartable
scripts/podman.sh scripts/build-freertos.sh        # the firmware: trim, default, trim-netdemo, trim-restartable
scripts/podman.sh python -m pytest -v tests        # 30 tests and 5 skipped, about 110 s, default configuration on Linux
scripts/podman.sh env SPIKE_BUILD=linux-trim python -m pytest -v tests   # the trimmed one on Linux
scripts/podman.sh env SPIKE_BUILD=linux-trim-restartable python -m pytest -v tests --ignore tests/test_freertos.py
scripts/podman.sh scripts/size.sh                  # code and static RAM on a Cortex-M4
```

`scripts/fetch.sh` fetches coreMQTT v5.0.2, backoffAlgorithm v1.4.2,
Mbed TLS v4.1.2, and for the firmware FreeRTOS-Kernel V11.3.3 and
FreeRTOS-Plus-TCP V4.4.2 (PoC-1's). It applies
`patches/tf-psa-crypto-mbedtls-4.1.2.patch`, PoC-1's change to the PSA
driver dispatch. The clients are `build/linux/spike-client`,
`build/linux-trim/spike-client` and
`build/linux-trim-restartable/spike-client`; the firmware is
`build/fw-trim/spike-fw.axf`, `build/fw-default/spike-fw.axf` and
`build/fw-trim-restartable/spike-fw.axf`, with the small network
configuration, and `build/fw-trim-netdemo/spike-fw.axf` with PoC-1's
(finding 13).
Measurements go to `build/measurements.jsonl`, and the harness's journal to
`harness.db`.

## The tests

The device speaks TLS to the harness's `MqttProxy`, which plays the cloud
service:
- it has a certificate from a test cloud CA, which the device trusts;
- it checks the device's certificate against the manufacturer's root only;
- it opens TLS to Mosquitto upstream, with a certificate named after the
  IDevID's common name.

Each test's token is made by `pkcs11-tool`. The key is generated in the
token, and the IDevID (no expiry, HardwareModuleName in subjectAltName) and
its CA are written next to it. The 19 Linux tests pass with `default` and
`trim`, which skip the 5 restartable ECC tests; with `trim-restartable` all
24 run except the one for builds without it. The 11 firmware tests pass.

`tests/test_whole_path.py`:

| Test | Checks |
|---|---|
| `test_connects_over_tls_with_the_idevid` (TLS 1.2, 1.3) | The handshake runs in 16 or 14 steps, with one signature in the token. The proxy sees the IDevID, chained to the manufacturer's root through the CA the device sent. CONNECT, SUBSCRIBE, PUBLISH and PUBACK both ways. DISCONNECT on SIGTERM (then close_notify, not checked). The key stays in the token, sensitive and not extractable (ID-3). Mbed TLS returns all its heap. |
| `test_the_handshake_arrives_a_few_bytes_at_a_time` (1.2, 1.3) | Each socket read returns at most 7 bytes (TEST ONLY, `--recv-chunk 7`): 126 to 147 reads instead of 14. The handshake, the MQTT packets and a 300-byte PUBLISH still arrive, and no step waits. |
| `test_unacknowledged_message_is_resent_with_dup` | MQTT-6 over TLS: the proxy holds a PUBACK and drops the connection. After a new handshake the session is present, and the message is resent with DUP and the same packet ID. |
| `test_keep_alive_and_a_lost_pingresp` | Keep-alive 1 s over TLS. The proxy drops a PINGRESP. The client gives up the connection 1 s later and reconnects to its session. |
| `test_an_untrusted_server_is_refused_with_backoff` | The device trusts another CA. Four handshakes fail on the certificate check (`verify` not 0). The delays stay under the backoff caps (500, 1000, 2000, 4000 ms), and no CONNECT is sent. |
| `test_a_device_the_cloud_does_not_trust_is_refused` (1.2, 1.3) | The proxy trusts another manufacturer's root. Nothing reaches the broker, the backoff keeps growing, and the device's logs differ by version (finding 2). |
| `test_the_certificates_must_fit_the_send_buffer` (1.2, 1.3; at the limit, one byte over) | The IDevID is padded with an unknown extension so that the client's Certificate message is exactly the send buffer's size (2,048 trimmed, 16,384 by default), or one byte more. At the limit the device connects; one byte over, it refuses at start with `identity.error` and exits (finding 7). |

`tests/test_name_resolution.py`, with the device given its own DNS server
(`tests/dns_server.py`, which journals every query):

| Test | Checks |
|---|---|
| `test_looks_the_name_up_and_connects` | One query, for an IPv4 address only; the client connects to the address and publishes. |
| `test_a_dns_server_that_does_not_answer` | Two tries of 200 ms, then c-ares gives up (`dns.failed`, about 660 ms). The loop kept running in the resolving state, with short steps. After the backoff the client asks again, and connects once the server answers. |
| `test_an_unknown_name_backs_off` | NXDOMAIN four times: one query per attempt, growing backoff delays, and no TCP connection. |
| `test_every_attempt_looks_the_name_up_again` (TTL 0 s, 60 s) | After a lost connection the client resolves again: a new query with a TTL of 0, c-ares's cached answer with 60. |

`tests/test_freertos.py`, the firmware in QEMU against the same proxy,
which QEMU's user network reaches at 10.0.2.2:

| Test | Checks |
|---|---|
| `test_firmware_runs_the_whole_path` (trim, default, trim-netdemo; TLS 1.2, 1.3) | The handshake with one signature in the token; the proxy sees the IDevID. CONNACK, SUBACK, a PUBLISH and its PUBACK, and a message from the cloud. After 10 s the firmware stops the client: DISCONNECT reaches the proxy, Mbed TLS returns all its heap, and QEMU exits with 0. Records the RAM, the client's and the network stack's. |
| `test_firmware_refuses_a_broker_it_does_not_trust` | The firmware trusts another CA: the handshake fails on the certificate, the client backs off, and QEMU exits with 1. |
| `test_restartable_ecc_splits_the_chain_check` (no limit, 2000, 500, 200 operations) | `fw-trim-restartable`, TLS 1.2: the handshake has ECC slices exactly when there is a limit, connects and publishes, and Mbed TLS returns all its heap. Records the steps' times (finding 14). |

`tests/test_restartable_ecc.py`, restartable ECC on Linux (finding 14):

| Test | Checks |
|---|---|
| `test_the_chain_check_runs_in_steps_in_tls12` (no limit, 2000, 500, 100 operations) | ECDHE-ECDSA over TLS 1.2: no ECC slices without a limit, at least two with one (the chain and the ServerKeyExchange signature). The client connects and publishes, and Mbed TLS returns all its heap. |
| `test_tls13_is_not_split` | With a limit and TLS 1.3, no step is split: Mbed TLS 4.1's limitation. |
| `test_a_limit_without_restartable_ecc_is_refused` | Builds without `MBEDTLS_ECP_RESTARTABLE`: `--ecc-max-ops` is refused at start with `identity.error`, not ignored. |

Every Linux test also checks that no step took 50 ms or more. That limit
is generous, for a busy container; the real steps are about 5 ms at most.

## Measurements

### Linux, x86-64

In the container; 3 runs of each build's suite. The cipher suite is the
server's choice among those the client offers.

| | default, TLS 1.2 | default, TLS 1.3 | trim, TLS 1.2 | trim, TLS 1.3 |
|---|---|---|---|---|
| Cipher suite | ECDHE-ECDSA-AES-256-GCM-SHA384 | AES-256-GCM-SHA384 | ECDHE-ECDSA-AES-128-GCM-SHA256 | AES-128-GCM-SHA256 |
| Handshake | 8 to 12 ms | 9 to 10 ms | 7 to 16 ms | 8 to 11 ms |
| Handshake steps | 16 | 14 | 16 | 14 |
| Longest step | 2.2 to 3.9 ms | 2.3 to 2.6 ms | 1.7 to 4.7 ms | 2.5 to 3.1 ms |
| Signature in the token (SoftHSM2) | 0.17 to 0.31 ms | 0.15 to 0.19 ms | 0.15 to 0.30 ms | 0.20 to 0.22 ms |
| Bytes sent / received in the handshake | 1,441–1,443 / 841–843 | 1,609 / 969–970 | 1,381–1,382 / 873–875 | 1,485–1,501 / 984–987 |
| Mbed TLS heap before connecting | 42,715 | 42,715 | 25,311 | 25,311 |
| Mbed TLS heap, peak | 62,066 | 63,385 | 30,484 | 30,604 |
| Mbed TLS allocations | 9,437 | 9,583 | 4,676 | 4,754 |
| `sizeof(client_t)` | 11,456 | 11,456 | 9,800 | 9,800 |

With the savings of finding 7; the Linux build keeps coreMQTT's 4 KiB
buffer. The heap figures were the same to within 5 bytes in every run. The
longest step was the server's chain check in every run.

The heap before connecting is mostly the two TLS record buffers, which
`mbedtls_ssl_setup()` allocates once (16 KiB in and 16 KiB out by default,
16 KiB and 2 KiB trimmed), and the IDevID and its CA (finding 8). Mbed TLS
returns all its heap when the client stops.

c-ares, with `--dns-server`: 2.9 KB held after `ares_init_options()` (a
peak of 4.3 KB), 3.9 KB while connected, and a peak of 137.5 KB during a
lookup (finding 5).

### Cortex-M4, code and static RAM

`scripts/size.sh`: `arm-none-eabi-gcc` 14.2, `-Os -mcpu=cortex-m4
-mthumb`, unused sections removed. `size/main.c` uses the client as the
event loop does, and `size/stubs.c` stands in for the platform: its
sockets, name lookup, token, entropy and clock. Logging is compiled out
(`POC_SIZE_ONLY`). `size/mapsize.py` reads the linker map. It shares the
merged string constants out by each library's own strings.

| Bytes, flash / static RAM | trim | trim, TLS 1.2 only | default |
|---|---|---|---|
| State machine (`client.c`, `mqtt_conn.c`) | 2,680 / 4 | 2,664 / 4 | 2,729 / 4 |
| TLS transport and identity | 1,743 / 0 | 1,743 / 0 | 1,748 / 0 |
| Token bridge (`p11.c`, the driver) | 1,497 / 20 | 1,497 / 20 | 1,498 / 20 |
| coreMQTT 5.0.2 | 13,874 / 0 | 13,874 / 0 | 13,874 / 0 |
| backoffAlgorithm 1.4.2 | 70 / 0 | 70 / 0 | 70 / 0 |
| Mbed TLS: TLS | 21,699 / 0 | 11,467 / 0 | 150,596 / 460 |
| Mbed TLS: X.509 | 7,479 / 0 | 7,476 / 0 | 19,875 / 0 |
| Mbed TLS: TF-PSA-Crypto | 45,824 / 624 | 44,305 / 624 | 134,091 / 9,398 |
| The loop (`main.c`) and `client_t` | 294 / 5,400 | 293 / 5,392 | 296 / 6,976 |
| **All of the client** | **95,160 / 6,048** | **83,389 / 6,040** | **324,777 / 16,858** |
| C library (newlib-nano), not counted | 14,264 / 596 | 14,262 / 596 | 14,738 / 596 |

With restartable ECC (`trim-restartable`, `trim-tls12-restartable`;
finding 14), Mbed TLS grows by 4,944 and 4,936 bytes, and the whole client
is 100,112 / 6,056 and 88,333 / 6,048. The transport's handshake counters
(finding 14) added 90 bytes of code and 16 of `client_t` to every
configuration.

The size build uses coreMQTT's buffer at 1 KiB, as the firmware does.

`client_t` on the Cortex-M4, 5,400 bytes (12,544 before finding 7's
savings):

| Part | Bytes |
|---|---|
| The send queue | 2,048 |
| The rest of the identity: two parsed certificate lists, the TLS configuration | 1,176 |
| coreMQTT's receive buffer (`CLIENT_BUFFER_MAX`, 1 KiB; was 4 KiB) | 1,024 |
| `mbedtls_ssl_context` | 232 |
| The token bridge's `p11_identity_t`: pointers to the certificates, the public key (was two 2 KiB buffers more) | 184 |
| coreMQTT's context, the slots, the resolver, the transport's counters, the rest | 736 |

### Cortex-M3 in QEMU, heap and stack

The spike's own client on FreeRTOS (`freertos/`), with Mbed TLS 4.1.2 and
PoC-1's stub PKCS#11 token on PSA; 3 runs each, after the savings.

| | default, TLS 1.2 | default, TLS 1.3 | trim, TLS 1.2 | trim, TLS 1.3 |
|---|---|---|---|---|
| `sizeof(client_t)` | 6,976 | 6,976 | 5,400 | 5,400 |
| Mbed TLS heap before connecting | 41,140 | 41,139 | 23,781 | 23,781 |
| Mbed TLS heap, peak | 77,172 | 76,900 | 29,945 | 30,049 |
| Mbed TLS allocations | 10,469 | 10,615 | 5,690 | 5,769 |
| Client task stack, used | 4,268 | 3,980 | 2,444 | 2,828 |
| Handshake steps | 16 | 14 | 16 | 14 |
| Network stack, dynamic peak (small configuration) | 9,298 | 9,666 | 9,298 | 9,334 |

Each figure is the largest of the three runs; `client_t` and the stack
are from a later run, after finding 14's counters and log fields added 16
and 32 bytes; the runs differed by at
most 3 bytes of Mbed TLS's heap, none in stack, and once by 332 bytes in
the network stack's (packets in flight). The stub token signs with Mbed
TLS's own ECDSA, so its work is in these numbers; a secure element would
sign outside Mbed TLS's heap. The stack includes logging (newlib's
`vfprintf`), which a product may leave out. QEMU doesn't run at a real
Cortex-M3's speed: its times (a handshake of about 150 ms, a longest step
of 40 to 46 ms) say nothing about a device's (R-8).

Before the savings, the trimmed firmware measured `client_t` 12,544 bytes,
a heap of 24,771 before connecting and a peak of 35,031 (TLS 1.2) and
35,135 (TLS 1.3), and 2,424 and 2,792 bytes of stack.

## Findings

1. **A CA certificate without a Subject Key Identifier is refused by
   strict verifiers.** The test PKI, copied from PoC-1, issued the IDevID CA
   without one. Python 3.13's default TLS context sets
   `VERIFY_X509_STRICT`, so the proxy refused every handshake: "Missing
   Subject Key Identifier". In PoC-1, Mosquitto checked the IDevID without
   OpenSSL's strict flag and accepted it. RFC 5280 (4.2.1.2) requires the
   extension in CA certificates. A manufacturer's IDevID CA without it may
   be refused by a cloud service on current OpenSSL. Fixed in
   `tests/conftest.py`. tiny-test-harness's PKI already sets it.

2. **The device can't always tell that the cloud refused its certificate,
   and TLS 1.3 reports the refusal after the handshake.**
   - **TLS 1.2:** the server closes the connection as soon as the client's
     certificate fails, while the device is still sending its last flight.
     The device gets a reset (EPIPE, `MBEDTLS_ERR_NET_CONN_RESET`), the
     same as for a network fault, and never reads the alert.
   - **TLS 1.3:** the client's side of the handshake ends before the server
     checks the client's certificate. The device logs `tls.handshake`,
     sends CONNECT, and reads the server's fatal alert
     (`MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE`) where the CONNACK should be.

   So the client must not count a completed handshake as a working
   connection. It resets the backoff only on CONNACK, so a device the cloud
   refuses keeps backing off (CONN-3). For diagnostics, the client should
   report a fatal alert in the MQTT-connecting state as a refused
   certificate. The BIO first mapped every socket error to
   `MBEDTLS_ERR_SSL_INTERNAL_ERROR`. It now returns Mbed TLS's network
   errors, and the log carries `errno`.

3. **Mbed TLS reads a whole record in one step while the data is in the
   socket.** It calls the BIO until the record is complete, and returns
   `WANT_READ` only when the socket is empty. Seven-byte reads therefore add
   socket reads, but not handshake steps. Each step's time grows with the
   size of the record, which is at most 16 KiB (R-3). This costs little
   next to the chain check, but it is one more reason to ask the server for
   smaller records.

4. **The longest step is the server's certificate chain, not the
   signature.** Parsing the chain and verifying its ECDSA signature is one
   Mbed TLS state, and the slowest one in both versions. The ECDHE, and
   the signature in the token, are shorter on x86-64. On a
   microcontroller, a secure element signs in tens of ms, while software
   ECC runs on the CPU, so the order there needs measuring (R-8).

5. **c-ares takes 128 KiB for the length of each lookup.** For every read
   from a DNS socket, c-ares 1.34.9 asks its buffer for room for a whole
   65,535-byte datagram (`ares_process.c`, `read_conn_packets()`), and the
   buffer rounds that up to the next power of two: one 131,072-byte
   allocation.
   It is freed when the lookup ends; idle, c-ares holds 3 to 4 KB. On a
   Linux device this is usually acceptable, but it is the client's largest
   allocation by far, and it comes before each connection. Recorded for
   investigation as UP-7 in docs/upstream-issues.md: a UDP answer is at
   most 512 bytes without EDNS, and c-ares offers 1,232 with it.

6. **c-ares caches answers for their TTL.** Since c-ares 1.31.0 its query
   cache is on by default: it keeps successful answers, and NXDOMAIN, for
   the TTL the answer gives, at most an hour. So "every attempt looks the
   name up again" means: again once the TTL has passed. That is DNS working
   as meant: a cloud service that moves sets a short TTL. The test checks
   both a TTL of 0 and of 60 s. The test server's NXDOMAIN carries no SOA
   record, and c-ares asked again on every attempt. If a device should
   ignore the TTL, `ARES_OPT_QUERY_CACHE` with a maximum TTL of 0 turns the
   cache off.

7. **With the trimmed configuration the client meets MEM-2 and MEM-1.**
   Code: 95.2 KB of 96 KiB for the whole client, and 19.9 KB of 24 KiB for
   the core, coreMQTT and backoffAlgorithm. TLS 1.3 costs 11.8 KB of it
   (R-4). Mbed TLS's default configuration would be 324.8 KB.

   RAM: milestone 2's estimate, from PoC-1's firmware, was 57.8 KB against
   48 KiB. The spike's own client on FreeRTOS measured 51.1 KB (its stack
   is 5.7 KB smaller than PoC-1's blocking client's), and 38.9 KB after
   three savings. Measured on the Cortex-M3, TLS 1.3, one at a time:

   | Saving | `client_t` | Heap peak |
   |---|---|---|
   | The certificates in allocations of their own size, not two 2 KiB buffers (finding 8) | −4,096 | +1,055 |
   | coreMQTT's buffer at 1 KiB, the tests' largest packet, not 4 KiB (`CLIENT_BUFFER_MAX`, set by the build) | −3,072 | |
   | Mbed TLS's send buffer at 2 KiB, not 4 KiB (`MBEDTLS_SSL_OUT_CONTENT_LEN`) | | −6,145 |
   | Optional, not in the trimmed configuration: no PSA copies of callers' buffers (finding 10) | | −1,889 |

   The send buffer saved three times its 2 KiB: PSA copied each record it
   encrypted into a temporary buffer as large as the space left in the send
   buffer (finding 10).

   The limits that come with it:
   - **The client's Certificate message must fit the send buffer: a risk
     for devices whose certificates are large.** Mbed TLS doesn't fragment
     outgoing handshake messages. With 2 KiB, the IDevID and its CA can be
     at most 2,030 bytes of DER together with TLS 1.3, or 2,035 with TLS 1.2
     (a 4-byte handshake header, the list's 3 bytes, 3 bytes per certificate,
     and with TLS 1.3 a context byte and 2 bytes of extensions per
     certificate). The test certificates are about 1 KB, and typical ECC
     IDevIDs and their CAs fit, but a chain with long names, policies or
     many extensions may not. Without a check, every handshake would fail
     with `MBEDTLS_ERR_SSL_BUFFER_TOO_SMALL` (-0x008a), and the client would
     back off and retry forever. `identity.c` therefore counts the message
     at start (`identity.opened` logs it and the limit) and refuses a chain
     that doesn't fit with `identity.error`. A test pads the IDevID to the
     exact limit and one byte over, with TLS 1.2 and 1.3: at the limit it
     connects, which shows the count matches Mbed TLS's; one byte over,
     without the check, the handshake failed with -0x008a. The send buffer
     must be chosen from the device's own certificates (R-13). A 4 KiB one
     holds about 4,080 bytes of certificates; measured, it costs 6.1 KB more
     heap at the peak, about 45.0 KB in all, still within MEM-1.
   - **coreMQTT's buffer bounds the largest incoming packet.** The
     application sets it at build time.
   - **Smaller records (R-3)** would save 12 KB more (a 4 KiB receive
     buffer), if the server agrees (milestone 3). They are no longer needed
     for MEM-1's 48 KiB.

8. **The certificates were held twice, then in fixed buffers.** The token
   bridge copies the IDevID and its CA into its own buffers, and
   `mbedtls_x509_crt_parse_der()` copied them again onto Mbed TLS's heap.
   `identity.c` now uses `mbedtls_x509_crt_parse_der_nocopy()` on the
   bridge's copies, which live as long as the identity: 1.1 KB less heap.
   The bridge now reads each certificate's length from the token first and
   allocates just that (`p11.c`, with Mbed TLS's allocator, so the counted
   heap includes them): 1,055 bytes for the test certificates instead of
   two 2 KiB buffers.

9. **Some things the configuration can't remove.**
   - TLS 1.3 requires `MBEDTLS_SSL_KEEP_PEER_CERTIFICATE`
     (`mbedtls_check_config.h`), so the server's chain stays on the heap
     after the handshake. Without TLS 1.3 it could go.
   - AES can't be limited to 128-bit keys
     (`MBEDTLS_AES_ONLY_128_BIT_KEY_LENGTH`): PSA's random generator,
     CTR_DRBG, uses AES-256 for its 256-bit strength.
   - The C library adds 14.3 KB, mostly `snprintf` and the stdio code
     behind it, string functions, `gmtime_r` and `malloc`. It depends on the
     platform's C library, and other code on the device shares it. Whether
     MEM-2's "everything" counts it is a question for the owner; the
     client's own `snprintf` calls (the payload, the token's labels) could
     go.

10. **PSA copies callers' buffers, and that costs RAM in TLS: an optional
    saving.** By default TF-PSA-Crypto copies every input and output buffer
    a PSA function is given (`psa_crypto_local_output_alloc()`), in case the
    caller's memory is shared with another security domain. Instrumenting
    `heap.c` showed that the heap's peak was such a copy: an output buffer
    as large as the room left in the TLS send buffer, about 4 KB with a
    4 KiB send buffer. `MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS` turns the
    copies off: 1.9 KB less heap at the peak on the Cortex-M3, and 1.2 KB
    less code. Every test passed with it, so Mbed TLS's in-place record
    encryption works with it; only partly overlapping buffers aren't
    supported. On Linux the peak fell by only 0.1 KB: there it falls at
    another point of the handshake.

    The trimmed configuration keeps the copies (the owner's decision,
    2026-12-07). Turning them off is an optimization for when the security
    architecture allows it: when PSA runs in the client's own memory, with
    no trust boundary between them, as with Mbed TLS linked into the client
    on a Cortex-M4 or Linux. It must stay off where PSA calls cross a trust
    boundary, such as TF-M on a Cortex-M33; there the copies are on the
    secure side.

11. **FreeRTOS-Plus-TCP fits the loop, with three differences from POSIX**
    (`freertos/sockets.c`):
    - `FreeRTOS_select()` reports a connecting socket as writable before it
      is connected, because it has room to send. POSIX's "writable means
      connected" doesn't hold. The layer checks
      `FreeRTOS_issocketconnected()` while connecting, waking every 5 ms to
      look, since nothing else wakes the select at that moment.
    - There is no `SO_ERROR`: the connection state answers instead.
    - `FreeRTOS_closesocket()` drops what is still unsent, so a DISCONNECT
      and close_notify just written would be lost. `close()` calls
      `FreeRTOS_shutdown()`, which sends FIN once the data is out, and the
      socket is released later, when the peer has closed or after 2 s.

    Plus-TCP's own RAM is budgeted apart from MEM-1 (MEM-6, finding 13).

12. **PoC-1's firmware clock could go back by a tick.** `poc_now_us()`
    read the tick count and SysTick's counter with interrupts masked. If
    SysTick wrapped in between, its interrupt was still pending, and the
    time came out up to 1 ms early: one step measured −1 ms (as
    4,294,966,489 µs). The spike's copy checks the pending bit
    (`freertos/fw_platform.c`). PoC-1's firmware has the same bug; it only
    affects its measurements.

13. **The network stack needs about 12 KB, if it is configured for the
    client; FreeRTOS's demo settings take 99 KB** (MEM-6). Measured in the
    firmware, with TLS 1.3:
    - **dynamic:** FreeRTOS's heap (`freertos/rtos_heap.c`, heap_3
      counted). The client and idle tasks have static stacks, the kernel's
      timers are off, and Mbed TLS uses the C library's allocator, so only
      Plus-TCP allocates there: the driver's receive task, the network
      buffers, the sockets, their TCP windows and segment descriptors;
    - **static:** Plus-TCP's `.bss` and `.data` in the linker map
      (`size/mapsize.py build/fw-trim/spike-fw.map`), with the IP task's
      stack, which Plus-TCP allocates statically when FreeRTOS allows it.

    | | Small (`fw-trim`) | PoC-1's (`fw-trim-netdemo`) |
    |---|---|---|
    | IP task stack: size / used | 1,280 / 544 | 40,000 / 552 |
    | Driver's receive task stack: size / used | 640 / 192 | 16,000 / 216 |
    | Network buffers: descriptors / most in use | 8 / 1 | 60 / 2 |
    | TCP window each way | 2,920 (2 segments) | 10,000 |
    | TCP segment descriptors | 16 | 240 |
    | IPv6 | off | on |
    | **Static** | **2,583** | **45,475** |
    | **Dynamic, peak** | **9,334** | **53,972** |
    | **Network stack** | **11,917** | **99,447** |

    The small configuration (`freertos/FreeRTOSIPConfig.h`, the default;
    `SPIKE_NET=demo` builds PoC-1's) passes every firmware test, and the
    handshake took no longer: 143 to 146 ms against 145 to 147 in QEMU. The
    two tasks' stacks have at least twice what the tests used. It is a floor for one TLS
    connection, not a recommendation: a smaller TCP window means more round
    trips for large downloads, and other code on the device adds its own
    sockets. Also, the MPS2 driver sizes its receive task from
    `configMINIMAL_STACK_SIZE` (`nwRX_TASK_STACK_SIZE`), which PoC-1 had
    set to 2,000 words for the idle task: 16 KB that no-one counted.

    What the client needs from the stack, for integrators (MEM-6):
    - IPv4 and TCP, with `select()` (`ipconfigSUPPORT_SELECT_FUNCTION`) and
      one socket set;
    - one TCP socket while connected, and briefly two while a closed one
      sends its last data (`freertos/sockets.c`);
    - a TCP window of at least one segment each way. The client takes
      partial sends, and 2,920 bytes of send room held its largest TLS
      record (2 KiB of data);
    - later, DNS with callbacks for name lookup (one UDP socket).

    The C library, the kernel (333 bytes static) and the idle task's stack
    (1,024 bytes) are counted in neither.

14. **Restartable ECC splits the chain check, but the longest step only
    gets about a fifth shorter: ECDHE, which isn't split, is next** (R-8,
    EVT-4). With `MBEDTLS_ECP_RESTARTABLE` (`config/trim-restartable`),
    Mbed TLS 4.1 splits only a TLS 1.2 client's ECDHE-ECDSA handshake:
    - **split:** the server's chain (`SERVER_CERTIFICATE`) and its
      ServerKeyExchange signature, checked through PSA's interruptible
      verify (`psa_verify_hash_start()` and `_complete()`). A state that
      reaches the limit returns `MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS`, which
      `transport.c` treats as a step done: the loop runs it again without
      waiting;
    - **not split:** the ECDHE key pair and shared secret
      (`CLIENT_KEY_EXCHANGE`), the client's signature (in the token), and
      nothing at all in TLS 1.3.

    The one setting is `psa_interruptible_set_max_ops()`, in basic ECC
    operations, global to PSA (`identity.c`). Mbed TLS's own description of
    the option says the restartable operations don't use PSA; in 4.1 they
    do (`pk_wrap.c`). TF-PSA-Crypto also has interruptible key generation
    and key agreement (`psa_generate_key_iop_*()`,
    `psa_key_agreement_iop_*()`), but the TLS code doesn't use them: Mbed
    TLS issues 9784 and 9817, which the option's description cites.

    Measured on the Cortex-M3 in QEMU (`fw-trim-restartable`, TLS 1.2, one
    run each). QEMU's times say nothing about a device's, but they compare
    the steps with each other:

    | ECC operations per step | No limit | 2,000 | 500 | 200 |
    |---|---|---|---|---|
    | Handshake steps | 16 | 20 | 34 | 64 |
    | of which ECC slices | 0 | 4 | 18 | 48 |
    | Longest ECC slice | | 22.0 ms | 9.9 ms | 8.0 ms |
    | **Longest step** | **47.2 ms** (`SERVER_CERTIFICATE`) | **38.4 ms** (`CLIENT_KEY_EXCHANGE`) | **36.9 ms** (same) | **37.6 ms** (same) |
    | The steps' time, summed | 155.2 ms | 157.2 ms | 155.7 ms | 159.9 ms |
    | Mbed TLS heap, peak | 30,072 | 30,069 | 30,070 | 30,073 |

    The trimmed firmware without the option had a longest step of 40 to
    47 ms in the same state. On Linux (`linux-trim-restartable`) the
    pattern is the same: 4, 18 and 94 slices with 2,000, 500 and 100, and
    the longest step moves to `CLIENT_KEY_EXCHANGE`.

    So:
    - **the floor is ECDHE**, about four fifths of the chain check: two
      scalar multiplications in one PSA call. Lower limits only cut the
      slices, which stopped shrinking much below 500 operations (what
      bounds them wasn't measured);
    - **it costs little at run time:** the heap is the same, and the CPU
      time 3 % more at 200 operations;
    - **it costs 4.9 KB of code**, which takes the client with both TLS
      versions to 100.1 KB, over MEM-2's 96 KiB; with TLS 1.2 only it is
      88.3 KB;
    - **it does nothing for TLS 1.3**, which the client prefers.

    Worth having only with a TLS 1.2-only build, and only once ECDHE is
    split too (in Mbed TLS) or done elsewhere, in a hardware accelerator or
    the secure element; otherwise its 4.9 KB buy a fifth of the longest
    step. Decided: not in the first version (architecture, D-16).

## What is left

- **Milestone 3**, postponed by the owner on 2026-12-07 (it needs an AWS
  IoT Core test account from the owner):
  - JITR with the IDevID profile, and which certificates to send (ID-6);
  - smaller records with the maximum fragment length or record size limit
    extensions (R-3), and what that saves (finding 7).
- **The longest step on the reference devices** (R-8, EVT-4): ECDHE with
  restartable ECC, the chain check without it (finding 14). Whether Mbed
  TLS issues 9784 and 9817 (interruptible ECDHE in TLS) have moved, with
  the upstream reporting the owner postponed.
- **Name lookup on FreeRTOS:** `FreeRTOS_gethostbyname_a()` in the loop
  (with `ipconfigDNS_USE_CALLBACKS`); the firmware takes IPv4 addresses
  only.
- **The certificates on the reference devices:** that the IDevID and its
  CA fit the 2 KiB send buffer (finding 7, R-13).
- **Finding 10's saving**, once the security architecture is decided: on
  only where PSA calls cross no trust boundary.
- **Finding 2:** report a fatal alert during MQTT connecting as "the cloud
  refused the certificate", and log the alert's description.
- **Finding 5:** investigate c-ares's 128 KiB read buffer, and ask upstream
  (UP-7).
