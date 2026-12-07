# Spike: the whole path

Status, 2026-12-07: **milestone 1 of 3 done**: TLS in the event loop, on
Linux, against Mosquitto through tiny-test-harness's MQTT proxy.

The spike joins PoC-1 and PoC-2 with the smallest possible code
([requirements.md](../../docs/requirements.md), section 6). It runs:
- PoC-2's MQTT state machine (coreMQTT 5.0.2, MQTT 5);
- over Mbed TLS 4.1.2 (the 4.1 LTS, D-4);
- with the IEEE 802.1AR IDevID's key in a SoftHSM2 token, behind PoC-1's
  PSA driver;
- with backoffAlgorithm 1.4.2 for the reconnect delays.

| Milestone | Questions | State |
|---|---|---|
| 1. TLS in the event loop | 1: does the whole path stay free of blocking calls (EVT-4), and how long are the steps that can't be split (R-8)? | **Done** |
| 2. Name resolution and size | c-ares (D-13). 2: RAM and code of each piece, with a trimmed Mbed TLS (MEM-1, MEM-2, R-11) | Next |
| 3. AWS IoT Core | 3: smaller TLS records (R-3). 4: JITR with an IDevID, and which certificates to send (ID-6) | Needs a test account from the owner |

## Result of milestone 1

**Yes: nothing waits.** The TLS handshake is one more state of the
connection, stepped one Mbed TLS handshake state per loop step:
- 16 steps for TLS 1.2, 14 for TLS 1.3;
- the handshake takes about 10 ms on x86-64.

No step reads or writes more than the socket allows now. The longest step,
in every test, is the one that parses and verifies the server's
certificate chain (`MBEDTLS_SSL_SERVER_CERTIFICATE`): 2.2 to 3.3 ms on
x86-64. The ECDSA signature in the token takes 0.15 to 0.23 ms in SoftHSM2.

On a Cortex-M4 the chain check will take hundreds of milliseconds (R-8).
It can only be split with restartable ECC, which Mbed TLS offers only
without PSA (architecture, section 5): see "What is left".

PoC-2's session handling works over TLS unchanged (MQTT-6), and so does
keep-alive. A server the device doesn't trust is refused on the
certificate (TLS-4). The client then backs off with full-jitter delays
that grow up to 4 s (CONN-3).

## How it works

```
loop (main.c): poll(socket, next deadline) ──> client_step(now_ms)
                                                   │
state machine (client.c):                          ▼
  Idle ─> TcpConnecting ─> TlsHandshake ─> MqttConnecting ─> Connected ─> Backoff ─> ...
                              │                │                  │
  transport.c:                │ one mbedtls_ssl_handshake_step()
                              │ per loop step; WANT_READ/WANT_WRITE: wait in poll()
  mqtt_conn.c (PoC-2):                         │ CONNECT, CONNACK over steps,
                                               │ MQTT_Connect() on the replay
  identity.c:   the token (p11.c) ─> PSA ─> Mbed TLS sees a key ID, never the key
```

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
  3. parse the certificates;
  4. wrap the token's key ID with `mbedtls_pk_wrap_psa()`.

  The device sends its IDevID and the IDevID CA (ID-6).
- **Reconnecting.** `mbedtls_ssl_session_reset()` before each new
  connection, and `TCP_NODELAY` (PoC-1, finding 4). backoffAlgorithm takes
  its random numbers from `psa_generate_random()`. Only a CONNACK resets the
  backoff, not a completed handshake (finding 2).

## Running it

Everything runs in a container (`Containerfile`: Debian trixie, GCC,
SoftHSM2, OpenSC, Mosquitto, tiny-test-harness 0.3.0):

```sh
scripts/podman.sh scripts/build.sh            # fetch the libraries, patch Mbed TLS, build
scripts/podman.sh python -m pytest -v tests   # 9 tests, about 10 s
```

`scripts/fetch.sh` fetches coreMQTT v5.0.2, backoffAlgorithm v1.4.2 and
Mbed TLS v4.1.2. It applies `patches/tf-psa-crypto-mbedtls-4.1.2.patch`,
PoC-1's change to the PSA driver dispatch. The client is
`build/linux/spike-client`. Measurements go to `build/measurements.jsonl`,
and the harness's journal to `harness.db`.

## The tests

`tests/test_whole_path.py`. The device speaks TLS to the harness's
`MqttProxy`, which plays the cloud service:
- it has a certificate from a test cloud CA, which the device trusts;
- it checks the device's certificate against the manufacturer's root only;
- it opens TLS to Mosquitto upstream, with a certificate named after the
  IDevID's common name.

Each test's token is made by `pkcs11-tool`. The key is generated in the
token, and the IDevID (no expiry, HardwareModuleName in subjectAltName) and
its CA are written next to it.

| Test | Checks |
|---|---|
| `test_connects_over_tls_with_the_idevid` (TLS 1.2, 1.3) | The handshake runs in 16 or 14 steps, with one signature in the token. The proxy sees the IDevID, chained to the manufacturer's root through the CA the device sent. CONNECT, SUBSCRIBE, PUBLISH and PUBACK both ways. DISCONNECT on SIGTERM (then close_notify, not checked). The key stays in the token, sensitive and not extractable (ID-3). |
| `test_the_handshake_arrives_a_few_bytes_at_a_time` (1.2, 1.3) | Each socket read returns at most 7 bytes (TEST ONLY, `--recv-chunk 7`): 126 or 144 reads instead of 14. The handshake, the MQTT packets and a 300-byte PUBLISH still arrive, and no step waits. |
| `test_unacknowledged_message_is_resent_with_dup` | MQTT-6 over TLS: the proxy holds a PUBACK and drops the connection. After a new handshake the session is present, and the message is resent with DUP and the same packet ID. |
| `test_keep_alive_and_a_lost_pingresp` | Keep-alive 1 s over TLS. The proxy drops a PINGRESP. The client gives up the connection 1 s later and reconnects to its session. |
| `test_an_untrusted_server_is_refused_with_backoff` | The device trusts another CA. Four handshakes fail on the certificate check (`verify` not 0). The delays stay under the backoff caps (500, 1000, 2000, 4000 ms), and no CONNECT is sent. |
| `test_a_device_the_cloud_does_not_trust_is_refused` (1.2, 1.3) | The proxy trusts another manufacturer's root. Nothing reaches the broker, the backoff keeps growing, and the device's logs differ by version (finding 2). |

Every test also checks that no step took 50 ms or more. That limit is
generous, for a busy container; the real steps are about 3 ms at most.

## Measurements

Linux, x86-64, in the container. The ranges are over 5 runs of the suite.

| | TLS 1.2 | TLS 1.3 |
|---|---|---|
| Cipher suite (the server's choice) | ECDHE-ECDSA-AES-256-GCM-SHA384 | AES-256-GCM-SHA384 |
| Handshake | 9 to 11 ms | 9 to 10 ms |
| Handshake steps | 16 | 14 |
| Longest step (always `SERVER_CERTIFICATE`) | 2.6 to 3.3 ms | 2.2 to 2.8 ms |
| Signature in the token (SoftHSM2) | 0.18 to 0.21 ms | 0.15 to 0.23 ms |
| Bytes sent / received in the handshake | 1,440 / 843 | 1,609 to 1,625 / 969 |
| Socket reads in the handshake, normal / 7 bytes each | 14 / 126 | 14 / 144 |

The bytes sent include the device's two certificates, about 1 KB.
`sizeof(client_t)` is 15.1 KB on x86-64, of which:
- `mbedtls_ssl_context` and the identity are a small part;
- 4 KiB is coreMQTT's receive buffer (1 KiB in the tests);
- 2 KiB is the send queue.

Mbed TLS's buffers are on the heap and aren't counted yet. The binary is
627 KB of code on x86-64 with Mbed TLS's default configuration. That isn't
a useful number: milestone 2 measures a trimmed configuration for a
Cortex-M4.

## Findings

1. **A CA certificate without a Subject Key Identifier is refused by
   strict verifiers.** The test PKI, copied from PoC-1, issued the IDevID CA
   without one. Python 3.13's default TLS context sets
   `VERIFY_X509_STRICT`, so the proxy refused every handshake: "Missing
   Subject Key Identifier". In PoC-1, Mosquitto checked the IDevID without
   OpenSSL's strict flag and accepted it. RFC 5280 (4.2.1.2) requires the
   extension in CA certificates. A manufacturer's IDevID CA without it may
   be refused by a cloud service on current OpenSSL. Fixed in `tests/conftest.py`.
   tiny-test-harness's PKI already sets it.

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

## What is left

- **Milestone 2:**
  - c-ares for name resolution (D-13), as one more state;
  - the RAM and code of each piece for a Cortex-M4, with a trimmed Mbed TLS
    configuration (MEM-1, MEM-2, R-11, PoC-1 finding 7), and Mbed TLS's
    heap measured with a counting allocator.
- **Milestone 3** (needs an AWS IoT Core test account from the owner):
  - JITR with the IDevID profile, and which certificates to send (ID-6);
  - smaller records with the maximum fragment length or record size limit
    extensions (R-3).
- **Restartable ECC** (`MBEDTLS_ECP_RESTARTABLE`): check whether Mbed TLS
  4.1 can split the chain check and ECDHE at all with PSA. Otherwise
  measure those steps on QEMU or the first board, against EVT-4.
- **Finding 2:** report a fatal alert during MQTT connecting as "the cloud
  refused the certificate", and log the alert's description.
