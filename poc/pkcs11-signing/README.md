# PoC-1: PKCS#11 signing in Mbed TLS

Status, 2026-12-07: **parts 1, 2 and 4 done on Linux, and R-9 answered on
Linux. Part 3 done with Mbed TLS 4: the client runs as FreeRTOS firmware in
QEMU.** Mbed TLS 3.6 with corePKCS11 on FreeRTOS is not done, see "What is
left".

The question, from [requirements.md](../../docs/requirements.md), section 6:
can Mbed TLS sign the TLS handshake with an IDevID key that stays in a
PKCS#11 token, in Mbed TLS 3.6 and 4.x, and what does it cost?

## Result

**Yes, on both versions, with the supported mechanism: a PSA opaque driver
(architecture, section 6.2, option B).**

| PoC-1 question | Answer |
|---|---|
| 1. TLS 1.2 and 1.3 handshake, ECDSA P-256 key in SoftHSM2, key non-extractable | Works. The broker accepts the IDevID, and tiny-test-harness confirms the key was generated in the token and can never leave it. |
| 2. Mbed TLS 3.6 LTS (3.6.8) and 4.x (4.3.0) | Both work with the same driver code and the same changes to Mbed TLS. P-384 works too (ID-5). |
| 3. FreeRTOS in QEMU with corePKCS11 | **Done with Mbed TLS 4 and a stub token instead of corePKCS11**, which supports only Mbed TLS 2.x and 3.x (see "Findings"). FreeRTOS 11.3.3 and FreeRTOS-Plus-TCP 4.4.2 on QEMU's Cortex-M3 board connect to the broker with TLS 1.2 and 1.3. The token re-enters the PSA core from `sign_hash` under real FreeRTOS mutexes, as R-9 predicted (sections "R-9" and "Part 3"). |
| 4. Code size and signing time | The bridge is 447 lines and about 3.4 KB of x86-64 code. Signing takes 0.14 to 0.18 ms for P-256 in SoftHSM2, once per handshake. |

## How it works

```
TLS (Mbed TLS) ──> pk context wrapping PSA key ID 0x7fff0000
                     │  mbedtls_pk_wrap_psa() in 4.x, mbedtls_pk_setup_opaque() in 3.6
                     ▼
PSA core ──> "built-in key": mbedtls_psa_platform_get_builtin_key()
                     │  says it lives at our location, read-only
                     ▼
dispatch layer ──> iotc_p11 opaque driver (driver/iotc_p11_driver.c)
                     │  sign_hash, export_public_key, get_builtin_key
                     ▼
PKCS#11 (src/p11.c) ──> C_Sign with CKM_ECDSA in a read-only session
```

- The IDevID key is a PSA **built-in key**: it already exists, so PSA never
  imports or generates it. Its lifetime is **read-only** (ID-4).
- PKCS#11's ECDSA signature (r ‖ s) is already PSA's format, so the driver
  converts nothing.
- The certificate and the issuing CA's certificate are read from the token
  too, and sent in the handshake (ID-6).

**What has to be patched in Mbed TLS.** Two of the four driver entry points
are generated from a JSON description. The other two, `sign_hash` and the
key buffer size, must be added to the dispatch templates by hand: Mbed TLS
doesn't generate them yet (its `psa-driver-example-and-guide.md`). The
patches are in `patches/`: 18 lines added to the two templates, plus the
driver's JSON description. The changes are the same for 3.6.8 and 4.3.0.

The build differs between the versions in one way: Mbed TLS 3.6 keeps the
generated dispatch layer in its source tree, so `scripts/fetch-mbedtls.sh`
regenerates it after patching. Mbed TLS 4 generates it during the build.

## Running it

Needs only Podman:

```sh
scripts/podman.sh scripts/build.sh               # fetch, patch, build both versions
scripts/podman.sh scripts/build-freertos.sh      # the FreeRTOS firmware (part 3)
scripts/podman.sh python -m pytest -v tests      # 39 tests, about 30 s
```

Measurements are appended to `build/measurements.jsonl`.

The tests (`tests/test_pkcs11_signing.py`) use tiny-test-harness 0.3.0:

| Test | Shows |
|---|---|
| `test_connects_with_the_key_in_the_token` (3.6 and 4, TLS 1.2 and 1.3) | Handshake with one signature in the token, CONNACK accepted, the broker's user name is the IDevID's CN, and the key is protected. |
| `test_p384_key` | P-384 with SHA-384. |
| `test_broker_rejects_a_certificate_for_another_key` | The token's key doesn't match the certificate, and the broker logs "bad signature". So the server really checks the token's signature. |
| `test_broker_rejects_a_device_without_its_ca_certificate` | The broker trusts only the manufacturer's root, so the client must send the IDevID CA's certificate. |
| `test_wrong_pin_stops_before_connecting` | A wrong PIN stops the client at `C_Login`. |
| `test_reentrancy.py` | R-9, see the next section. |
| `test_freertos.py` | Part 3: the firmware in QEMU, see "Part 3". |

The test PKI imitates JITR (CLOUD-5): a manufacturer root and IDevID CA, and
a separate cloud CA for the broker. The IDevIDs have the 802.1AR fields:
serialNumber in the subject, HardwareModuleName in subjectAltName, and
notAfter 99991231235959Z (ID-7). Mbed TLS parses them without trouble.

## R-9: a token on the same Mbed TLS

On FreeRTOS, a software token such as corePKCS11 uses the same Mbed TLS as
the client. A TLS signature then re-enters the PSA core:

```
psa_sign_hash(IDevID)                 outer call, PSA core
  -> iotc_p11 driver sign_hash
    -> C_Sign                         the token
      -> psa_sign_hash(volatile key)  inner call, same PSA core
```

`poc-client-reentrant` tests exactly this on Linux. It links in a stub
token, `src/psa_token.c`, that signs with Mbed TLS's own PSA API. Each Mbed
TLS version is built twice: as before, and with Mbed TLS's mutexes
(`MBEDTLS_THREADING_C`, the `-mt` builds), as an RTOS build would be.

**Result: re-entry from `sign_hash` works in every combination.** That is
3.6 and 4, with and without mutexes, TLS 1.2 and 1.3, and the token's key
either imported once or imported and destroyed inside every signature
(`PSA_TOKEN_MODE=lazy`, as corePKCS11 on Mbed TLS 3.6 does). The tests
check that the inner call really ran inside the outer one.

The reason, from the 4.3.0 source (`psa_crypto_slot_management.c`): the
PSA core takes its key slot mutex only while it finds or loads a key. It
releases the mutex before it calls the driver's `sign_hash`.

**But a built-in key is loaded with the mutex held.** The core calls the
driver's `get_builtin_key`, and `get_key_buffer_size`, under the key slot
mutex. Mbed TLS's mutexes are not recursive, so a PSA call from there waits
forever. The tests show it: with the hazard hook
(`POC_HAZARD_PSA_IN_GET_BUILTIN_KEY`), the `-mt` builds hang, while the
builds without mutexes carry on. **Rule for the real driver: those two
entry points must not call PSA or the token.** This one doesn't: it reads
the public key and curve once, in `p11_open()`, before TLS starts.

**corePKCS11 has a problem of its own here** (from reading its code, not
tested): its `C_Initialize` re-initialises Mbed TLS's three global PSA
mutexes (`core_pkcs11_mbedtls.c`, for Mbed TLS 3.6.3 and later). That is
safe only if it runs before anything else uses PSA. If another task uses
PSA at that moment, it is a race, and on FreeRTOS it would also leak the
old mutexes. So with corePKCS11, `C_Initialize` must come before any other
PSA use.

## Part 3: FreeRTOS in QEMU, Mbed TLS 4

The firmware (`freertos/`) runs the same client code as Linux
(`src/client.c`, `src/p11.c`, the driver and the stub token) on QEMU's
`mps2-an385` board, a Cortex-M3:

- **FreeRTOS 11.3.3 and FreeRTOS-Plus-TCP 4.4.2**, with the board files and
  the LAN9118 network driver from FreeRTOS's QEMU demo. QEMU's user network
  takes the firmware's connection to 10.0.2.2 to the host's 127.0.0.1,
  where the broker listens.
- **Mbed TLS 4.3.0 with its mutexes** (`MBEDTLS_THREADING_ALT`): mutexes and
  condition variables on FreeRTOS semaphores (`freertos/fw_platform.c`).
  No files, no wall clock, no POSIX sockets (`freertos/*-user.h`).
- **The token** is `src/psa_token.c`, linked in. Its objects come from a
  configuration blob that the test writes and QEMU loads into RAM: the key,
  the IDevID and its CA, the broker's address and trust anchors, and an
  entropy seed. **The entropy is a test stand-in**: QEMU's board has no
  TRNG, so a PRNG stretches a seed from the test. A real board uses its
  TRNG (SEC-2).
- The firmware writes its JSON log events to UART0, which QEMU sends to its
  stderr, and stops QEMU through semihosting with the client's exit code.
  So tiny-test-harness's `DutProcess` runs QEMU exactly like the Linux
  binary, with the log contract on.

`tests/test_freertos.py`, 5 tests:

| Test | Shows |
|---|---|
| `test_firmware_connects_with_its_idevid` (TLS 1.2 and 1.3, token key imported once or in every signature) | Handshake with the signature in the token, inside the driver; CONNACK accepted; the broker's user name is the IDevID's CN; Mbed TLS returns all its heap afterwards. |
| `test_firmware_rejects_an_untrusted_broker` | With the wrong trust anchor, the firmware stops the handshake (TLS-4). |

**R-9 on FreeRTOS.** The token's `psa_sign_hash` runs inside the driver's
`sign_hash` and succeeds, with Mbed TLS's key slot mutex being a FreeRTOS
mutex. FreeRTOS mutexes from `xSemaphoreCreateMutex()` are not recursive
either, so the `get_builtin_key` rule holds here too. That case was not run
on the firmware.

### Firmware measurements

Flash and RAM, from the linker map (`-Os`, Mbed TLS's default configuration
minus server, DTLS, debug and file code):

| Part | Flash | RAM (static) |
|---|---|---|
| TF-PSA-Crypto (PSA core and all default algorithms) | 131.8 KB | 9.2 KB |
| Mbed TLS (TLS) | 32.0 KB | 0.3 KB |
| Mbed TLS (X.509) | 10.9 KB | 0 |
| FreeRTOS-Plus-TCP | 29.6 KB | 4.6 KB |
| FreeRTOS kernel | 6.1 KB | 0.3 KB |
| The bridge: driver, PKCS#11 layer and stub token | 3.4 KB | 4.5 KB |
| The client, firmware glue and board | 3.7 KB | 0.7 KB |
| String literals of all of the above | 8.9 KB | |
| newlib and libgcc | 36.1 KB | 2.1 KB |
| **Total** | **263 KB** | **20 KB** |

The 4.5 KB of bridge RAM is the stub token's object buffers; a real token
keeps its objects itself.

At run time, for one connection (all four TLS and token mode combinations):

| | |
|---|---|
| Mbed TLS heap, peak | 76.5 to 76.8 KB, about 10,400 allocations |
| Mbed TLS heap after the connection | 0 bytes (no leak) |
| Client task stack, used | 11.0 KB (TLS 1.3) to 11.3 KB (TLS 1.2) of 16 KB |

**Times in QEMU are not Cortex-M times.** QEMU doesn't model the CPU's
speed, so the handshake (about 160 ms) and the token's signature (about
12 ms) only show that nothing waits on a timeout. The reference devices
(section 7) give the real numbers.

## Measurements

Container on an x86-64 laptop, SoftHSM2, broker on the same host.

| Mbed TLS | TLS | Curve | Handshake | Signature in the token |
|---|---|---|---|---|
| 3.6.8 | 1.2 | P-256 | 4.7 ms | 0.15 ms |
| 3.6.8 | 1.3 | P-256 | 4.8 ms | 0.16 ms |
| 4.3.0 | 1.2 | P-256 | 5.0 ms | 0.15 ms |
| 4.3.0 | 1.3 | P-256 | 4.7 ms | 0.14 ms |
| 3.6.8 | 1.3 | P-384 | 4.8 ms | 0.35 ms |
| 4.3.0 | 1.3 | P-384 | 4.9 ms | 0.32 ms |

TLS 1.2 rows are with `POC_TCP_NODELAY=1`, see the finding on handshake
time below. SoftHSM2 signs in software on a fast CPU. A secure element, and
the rest of the handshake on a Cortex-M, will be much slower (EVT-4).

Code size of the bridge (x86-64, `-Os`): the driver 554 bytes, the
PKCS#11 layer 2,894 bytes, and 40 bytes of data. Mbed TLS's own size is not
measured here: this PoC uses its default configuration. The spike will
measure a minimal one (MEM-2).

## Findings

1. **The opaque-driver route works, but needs a small patch to Mbed TLS.**
   Mbed TLS doesn't generate the `sign_hash` dispatch for out-of-tree
   drivers yet. The patch is small and the same for both versions, but we
   would carry it with every Mbed TLS update until upstream generates
   these entry points. Worth asking upstream about. (R-1: mostly retired.)
2. **corePKCS11 does not work with Mbed TLS 4.** Its Mbed TLS port uses the
   old crypto API (`mbedtls_ctr_drbg_*`, `mbedtls_pk_sign()` with an RNG
   callback, 291 `mbedtls_` calls), and its README says Mbed TLS 2.x or 3.x.
   Mbed TLS 4 removed that API. On FreeRTOS, corePKCS11 as a software token
   therefore means Mbed TLS 3.6. This affects D-4 and Q-2.
3. **R-9: re-entry works, with one rule.** A token on the same Mbed TLS
   may call PSA from inside our `sign_hash`, with or without mutexes. The
   driver's `get_builtin_key` and `get_key_buffer_size` must never call
   PSA, because the core holds its key slot mutex there (section "R-9").
   The PSA driver interface documents don't state either rule. Both come
   from the source and the tests.
4. **TLS 1.2 handshake time: 45 ms instead of 5 ms, because of TCP.** The
   client sends its Certificate, ClientKeyExchange and CertificateVerify as
   separate small writes, and Nagle's algorithm waits for the server's
   delayed ACK. With `TCP_NODELAY` the handshake takes 5 ms, like TLS 1.3.
   The real client should set `TCP_NODELAY`, or gather the handshake's
   writes. lwIP and FreeRTOS-Plus-TCP need the same check.
5. **The public key comes from the token's public key object.** Some secure
   elements keep no such object, so the client should be able to take the
   public key from the certificate instead (`src/p11.c`, comment in
   `p11_open()`).
6. **Mbed TLS 4 needs `export_public_key`.** `mbedtls_pk_wrap_psa()` reads
   the public key when it wraps the key. 3.6's `mbedtls_pk_setup_opaque()`
   doesn't, but providing it costs nothing.

7. **Mbed TLS 4's default crypto configuration dominates the firmware.**
   TF-PSA-Crypto is half of the 263 KB of flash, and its heap peak is about
   77 KB, mostly the two 16 KB TLS record buffers and X.509 parsing. Both
   are default settings, not limits, but MEM-2's budget of 96 KiB for
   everything is far away: trimming the crypto configuration is the first
   job of the spike.
8. **Debian's arm-none-eabi newlib doesn't support `%zu`**, even the full
   (not nano) build. The log lines came out corrupted, which the harness's
   log contract caught at once. The shared code now casts to `unsigned
   long`. The real client's logging should not depend on what libc's
   `printf` supports.
9. **Mbed TLS 4's threading needs condition variables too**, not only
   mutexes. On FreeRTOS they take a counting semaphore and a waiter count:
   about 60 lines (`freertos/fw_platform.c`).

### tiny-test-harness, as used here

What helped:
- `SoftToken` and `expect_protected_key()` gave the token and the
  non-extractable check in a few lines.
- The failure output showed the whole timeline, device and broker together.
  That made the TLS 1.3 case obvious at once: the broker's "bad signature"
  line arrives after the client thinks its handshake is done.
- `Mosquitto` with client certificates needed no setup of our own.
- `DutProcess` ran QEMU as the device with no changes: the firmware's UART
  goes to QEMU's stderr, and semihosting gives the exit code. The same
  tests and log contract cover the Linux binary and the firmware.

Gaps, to report to the harness project:
- `SoftToken` can't generate a key in the token or store a certificate.
  The tests use OpenSC's `pkcs11-tool` for both.
- No builder for IDevID-profile certificates. `tiny_test_harness.pki`
  signs CSRs. The tests build the PKI with `cryptography`.
- Not a gap but easy to trip over: a wait only searches after the
  previous match on that channel (harness EXP-7). Two checks on one broker
  log line need one wait.

## What is left

- **Part 3 with Mbed TLS 3.6 and corePKCS11.** The firmware runs with
  Mbed TLS 4 and the stub token. The 3.6 variant needs corePKCS11 as the
  token, with its `C_Initialize` run before any other PSA use.
- **A real token on a real board.** The stub keeps its key in RAM. A
  reference device with a secure element (section 7) gives the real
  signing and handshake times, and replaces the test entropy with a TRNG.
- **A minimal Mbed TLS configuration** for flash and heap: the spike
  (MEM-2).
