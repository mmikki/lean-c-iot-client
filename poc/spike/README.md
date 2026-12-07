# Spike: the whole path

Status, 2026-12-07: **milestones 1 and 2 of 3 done**: TLS in the event loop
and name resolution, on Linux against Mosquitto through tiny-test-harness's
MQTT proxy; and the code and RAM of each piece for a Cortex-M4.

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
| 3. AWS IoT Core | 3: smaller TLS records (R-3). 4: JITR with an IDevID, and which certificates to send (ID-6) | Needs a test account from the owner |

## Results

**Question 1: nothing waits** (milestone 1). The TLS handshake is one more
state of the connection, stepped one Mbed TLS handshake state per loop
step:
- 16 steps for TLS 1.2, 14 for TLS 1.3;
- the handshake takes about 10 ms on x86-64.

No step reads or writes more than the socket allows now. The longest step,
in every test, is the one that parses and verifies the server's
certificate chain (`MBEDTLS_SSL_SERVER_CERTIFICATE`): 1.5 to 3.5 ms on
x86-64. The ECDSA signature in the token takes 0.13 to 0.27 ms in
SoftHSM2. On a Cortex-M4 the chain check will take hundreds of
milliseconds (R-8; see "What is left" for splitting it).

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

**Question 2: the client's code fits MEM-2 with the trimmed configuration;
its RAM is about 9 KB over MEM-1** (milestone 2). On a Cortex-M4 at `-Os`:

| | Flash | Limit (MEM-2) |
|---|---|---|
| The core: state machine, TLS transport and identity, token bridge | 5.9 KB | |
| coreMQTT 5.0.2 and backoffAlgorithm | 13.9 KB | |
| **Core, coreMQTT and backoff** | **19.8 KB** | 24 KiB (24,576) |
| Mbed TLS 4.1.2, trimmed (`config/trim`) | 75.0 KB | |
| **All of the client** | **95.1 KB** | 96 KiB (98,304) |
| The same with TLS 1.2 only | 83.3 KB | |
| The same with Mbed TLS's default configuration | 324.7 KB | |

R-11 is retired: the core and its PAL glue are 5.9 KB, well within the
10 KB that MQTT 5 left. The C library adds 14.3 KB that depends on the
platform; it isn't counted above (finding 9).

RAM, for one connection with TLS 1.3:

| | Bytes | How it was measured |
|---|---|---|
| The client's state (`client_t`), static | 12,544 | Cortex-M4 build |
| Mbed TLS's static data | 624 | Cortex-M4 build |
| Mbed TLS's heap, peak | 36,172 | Cortex-M3 in QEMU: PoC-1's firmware with this configuration (fw-4.1-trim) |
| The client task's stack, used | 8,448 | The same |
| **Total** | **57,788** | MEM-1: 48 KiB (49,152) with 16 KiB records |

Finding 7 says where the RAM goes, and what would bring it under MEM-1.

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

## The Mbed TLS configurations

Each directory under `config/` holds the two user files for Mbed TLS and
TF-PSA-Crypto:

- `config/default`: Mbed TLS's defaults, with what the spike needs (no
  session tickets, built-in keys for the token's key). For comparison.
- `config/trim`: a TLS 1.2 and 1.3 client with ECDHE-ECDSA on P-256,
  AES-128-GCM and SHA-256, and nothing else:
  - one cipher suite for each version;
  - a 16 KiB receive buffer (MEM-1, until R-3 is known) and a 4 KiB send
    buffer;
  - AES tables in flash, not RAM;
  - no RSA, DHE, PSK, DTLS, server code, X.509 writing, session tickets,
    error strings or self-tests.

The size build (`size/`) adds what a board without POSIX lacks: no
sockets, files or OS entropy source, and the platform's clock.
`size/config/trim-tls12` is `trim` without TLS 1.3, for R-4.

## Running it

Everything runs in a container (`Containerfile`: Debian trixie, GCC,
`arm-none-eabi-gcc`, SoftHSM2, OpenSC, Mosquitto, c-ares 1.34.9,
tiny-test-harness 0.3.0):

```sh
scripts/podman.sh scripts/build.sh                 # fetch, patch Mbed TLS, build both configurations
scripts/podman.sh python -m pytest -v tests        # 14 tests, about 15 s, default configuration
scripts/podman.sh env SPIKE_BUILD=linux-trim python -m pytest -v tests   # the trimmed one
scripts/podman.sh scripts/size.sh                  # code and static RAM on a Cortex-M4
```

`scripts/fetch.sh` fetches coreMQTT v5.0.2, backoffAlgorithm v1.4.2 and
Mbed TLS v4.1.2. It applies `patches/tf-psa-crypto-mbedtls-4.1.2.patch`,
PoC-1's change to the PSA driver dispatch. The clients are
`build/linux/spike-client` and `build/linux-trim/spike-client`.
Measurements go to `build/measurements.jsonl`, and the harness's journal to
`harness.db`.

The heap and stack on a Cortex-M come from PoC-1's firmware built with the
trimmed configuration, in QEMU: `fw-4.1-trim` in
`poc/pkcs11-signing` (its `scripts/build-freertos.sh` and
`tests/test_freertos.py`). Its configuration,
`freertos/mbedtls-4-trim`, is a copy of `config/trim` on top of the
firmware's own.

## The tests

The device speaks TLS to the harness's `MqttProxy`, which plays the cloud
service:
- it has a certificate from a test cloud CA, which the device trusts;
- it checks the device's certificate against the manufacturer's root only;
- it opens TLS to Mosquitto upstream, with a certificate named after the
  IDevID's common name.

Each test's token is made by `pkcs11-tool`. The key is generated in the
token, and the IDevID (no expiry, HardwareModuleName in subjectAltName) and
its CA are written next to it. All 14 tests pass with both configurations.

`tests/test_whole_path.py`:

| Test | Checks |
|---|---|
| `test_connects_over_tls_with_the_idevid` (TLS 1.2, 1.3) | The handshake runs in 16 or 14 steps, with one signature in the token. The proxy sees the IDevID, chained to the manufacturer's root through the CA the device sent. CONNECT, SUBSCRIBE, PUBLISH and PUBACK both ways. DISCONNECT on SIGTERM (then close_notify, not checked). The key stays in the token, sensitive and not extractable (ID-3). Mbed TLS returns all its heap. |
| `test_the_handshake_arrives_a_few_bytes_at_a_time` (1.2, 1.3) | Each socket read returns at most 7 bytes (TEST ONLY, `--recv-chunk 7`): 126 to 147 reads instead of 14. The handshake, the MQTT packets and a 300-byte PUBLISH still arrive, and no step waits. |
| `test_unacknowledged_message_is_resent_with_dup` | MQTT-6 over TLS: the proxy holds a PUBACK and drops the connection. After a new handshake the session is present, and the message is resent with DUP and the same packet ID. |
| `test_keep_alive_and_a_lost_pingresp` | Keep-alive 1 s over TLS. The proxy drops a PINGRESP. The client gives up the connection 1 s later and reconnects to its session. |
| `test_an_untrusted_server_is_refused_with_backoff` | The device trusts another CA. Four handshakes fail on the certificate check (`verify` not 0). The delays stay under the backoff caps (500, 1000, 2000, 4000 ms), and no CONNECT is sent. |
| `test_a_device_the_cloud_does_not_trust_is_refused` (1.2, 1.3) | The proxy trusts another manufacturer's root. Nothing reaches the broker, the backoff keeps growing, and the device's logs differ by version (finding 2). |

`tests/test_name_resolution.py`, with the device given its own DNS server
(`tests/dns_server.py`, which journals every query):

| Test | Checks |
|---|---|
| `test_looks_the_name_up_and_connects` | One query, for an IPv4 address only; the client connects to the address and publishes. |
| `test_a_dns_server_that_does_not_answer` | Two tries of 200 ms, then c-ares gives up (`dns.failed`, about 660 ms). The loop kept running in the resolving state, with short steps. After the backoff the client asks again, and connects once the server answers. |
| `test_an_unknown_name_backs_off` | NXDOMAIN four times: one query per attempt, growing backoff delays, and no TCP connection. |
| `test_every_attempt_looks_the_name_up_again` (TTL 0 s, 60 s) | After a lost connection the client resolves again: a new query with a TTL of 0, c-ares's cached answer with 60. |

Every test also checks that no step took 50 ms or more. That limit is
generous, for a busy container; the real steps are about 3.5 ms at most.

## Measurements

### Linux, x86-64

In the container; 3 runs of each build's suite. The cipher suite is the
server's choice among those the client offers.

| | default, TLS 1.2 | default, TLS 1.3 | trim, TLS 1.2 | trim, TLS 1.3 |
|---|---|---|---|---|
| Cipher suite | ECDHE-ECDSA-AES-256-GCM-SHA384 | AES-256-GCM-SHA384 | ECDHE-ECDSA-AES-128-GCM-SHA256 | AES-128-GCM-SHA256 |
| Handshake | 7 to 12 ms | 5 to 9 ms | 7 to 12 ms | 8 to 10 ms |
| Handshake steps | 16 | 14 | 16 | 14 |
| Longest step | 1.8 to 2.9 ms | 1.5 to 2.4 ms | 1.7 to 3.5 ms | 1.8 to 2.3 ms |
| Signature in the token (SoftHSM2) | 0.16 to 0.25 ms | 0.13 to 0.20 ms | 0.16 to 0.27 ms | 0.17 to 0.21 ms |
| Bytes sent / received in the handshake | 1,442–1,444 / 841–844 | 1,609–1,625 / 968–969 | 1,379–1,384 / 874–875 | 1,501–1,517 / 984–986 |
| Mbed TLS heap before connecting | 41,660 | 41,660 | 26,304 | 26,304 |
| Mbed TLS heap, peak | 61,010 | 62,329 | 32,735 | 33,237 |
| Mbed TLS allocations | 9,435 | 9,581 | 4,673 | 4,752 |
| `sizeof(client_t)` | 15,512 | 15,512 | 13,856 | 13,856 |

The heap figures were the same to within 2 bytes in every run. The
longest step was the server's chain check in all but one run, where it was
the token's signature in TLS 1.3's CertificateVerify.

The heap before connecting is mostly the two TLS record buffers, which
`mbedtls_ssl_setup()` allocates once: 16 KiB in and 16 KiB out by default,
16 KiB and 4 KiB trimmed. Mbed TLS returns all its heap when the client
stops.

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
| State machine (`client.c`, `mqtt_conn.c`) | 2,786 / 4 | 2,774 / 4 | 2,791 / 4 |
| TLS transport and identity | 1,623 / 0 | 1,623 / 0 | 1,628 / 0 |
| Token bridge (`p11.c`, the driver) | 1,455 / 20 | 1,455 / 20 | 1,456 / 20 |
| coreMQTT 5.0.2 | 13,874 / 0 | 13,874 / 0 | 13,874 / 0 |
| backoffAlgorithm 1.4.2 | 70 / 0 | 70 / 0 | 70 / 0 |
| Mbed TLS: TLS | 21,687 / 0 | 11,455 / 0 | 150,596 / 460 |
| Mbed TLS: X.509 | 7,479 / 0 | 7,476 / 0 | 19,875 / 0 |
| Mbed TLS: TF-PSA-Crypto | 45,824 / 624 | 44,305 / 624 | 134,091 / 9,398 |
| The loop (`main.c`) and `client_t` | 294 / 12,544 | 293 / 12,536 | 296 / 14,120 |
| **All of the client** | **95,092 / 13,192** | **83,325 / 13,184** | **324,677 / 24,002** |
| C library (newlib-nano), not counted | 14,264 / 596 | 14,262 / 596 | 14,738 / 596 |

`client_t` on the Cortex-M4, 12,544 bytes:

| Part | Bytes |
|---|---|
| coreMQTT's receive buffer (`CLIENT_BUFFER_MAX`; the tests use 1 KiB of it) | 4,096 |
| The token bridge's copies of the IDevID and its CA (`p11_identity_t`, two 2 KiB buffers) | 4,272 |
| The send queue | 2,048 |
| The rest of the identity: two parsed certificate lists, the TLS configuration | 1,176 |
| `mbedtls_ssl_context` | 232 |
| coreMQTT's context, the slots, the resolver, the rest | 720 |

### Cortex-M3 in QEMU, heap and stack

PoC-1's firmware (FreeRTOS, FreeRTOS-Plus-TCP, its stub PKCS#11 token on
PSA), with Mbed TLS 4.1.2; 3 runs each.

| | fw-4.1 (default) | fw-4.1-trim |
|---|---|---|
| Mbed TLS heap, peak | 76.5 to 76.8 KB | 36.1 to 36.2 KB |
| Allocations | about 10,400 | about 5,600 |
| Client task stack, used | 11.0 to 11.3 KB | 8.0 to 8.4 KB |

The stub token signs with Mbed TLS's own ECDSA, so its work is in these
numbers; a secure element would sign outside Mbed TLS's heap. The stack is
PoC-1's blocking client's, with logging; the spike's own client hasn't run
on a Cortex-M yet.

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

7. **MEM-2 is met with the trimmed configuration; MEM-1 is about 9 KB
   over.** Code: 95.1 KB of 96 KiB for the whole client, and 19.8 KB of
   24 KiB for the core, coreMQTT and backoffAlgorithm. TLS 1.3 costs
   11.8 KB of it (R-4). Mbed TLS's default configuration would be 324.7 KB.

   RAM: 57.8 KB against 48 KiB. The levers, largest first, with the
   savings estimated:
   - **smaller records (R-3):** a 4 KiB receive buffer instead of 16 KiB
     saves 12 KB, if the server agrees (milestone 3);
   - **the token bridge** keeps both certificates in two 2 KiB buffers for
     the client's life (finding 8): buffers sized to the certificates, or
     parsing them where the device stores them, saves about 3 KB;
   - **coreMQTT's receive buffer** is 4 KiB, of which the tests use 1 KiB:
     sized to the application's largest message, about 3 KB;
   - **Mbed TLS's send buffer** of 4 KiB could be 2 KiB, since the send
     queue holds whole MQTT packets of at most 2 KiB: 2 KB.

   Without smaller records that is about 49.6 KB, right at MEM-1's limit.
   With them, about 37.6 KB, within 48 KiB but above the 32 KiB that MEM-1
   sets for smaller records. The heap and stack figures come from PoC-1's
   firmware; the spike's own client on a Cortex-M may differ. MEM-1 needs
   either these changes and a target measurement of the real client, or the
   owner's decision on the limit.

8. **The certificates were held twice.** The token bridge copies the
   IDevID and its CA into its own buffers, and `mbedtls_x509_crt_parse_der()`
   copied them again onto Mbed TLS's heap. `identity.c` now uses
   `mbedtls_x509_crt_parse_der_nocopy()` on the bridge's buffers, which live
   as long as the identity: 1.1 KB less heap. The buffers themselves are
   the next saving (finding 7).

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

## What is left

- **Milestone 3** (needs an AWS IoT Core test account from the owner):
  - JITR with the IDevID profile, and which certificates to send (ID-6);
  - smaller records with the maximum fragment length or record size limit
    extensions (R-3), and what that saves (finding 7).
- **Restartable ECC** (`MBEDTLS_ECP_RESTARTABLE`), to split the chain check
  (R-8, EVT-4). Mbed TLS 4.1 still offers it, but only for TLS 1.2 with
  ECDHE-ECDSA: the server's chain and its ServerKeyExchange signature are
  checked in steps limited by `psa_interruptible_set_max_ops()`, outside
  PSA. ECDH isn't split, and TLS 1.3 not at all. To try as a build
  variant, with `MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS` as one more "again".
- **The RAM levers of finding 7**, then the spike's own client on a
  Cortex-M in QEMU, for its real heap and stack.
- **Finding 2:** report a fatal alert during MQTT connecting as "the cloud
  refused the certificate", and log the alert's description.
- **Finding 5:** investigate c-ares's 128 KiB read buffer, and ask upstream
  (UP-7).
