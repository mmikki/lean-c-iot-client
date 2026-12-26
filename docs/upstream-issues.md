# Upstream issues

Bugs and shortcomings that the PoCs found in our dependencies. We want those
dependencies to be of high quality, so each entry is checked against the
project's issue tracker and its latest code, and reported if it is new.

Status values:

- **to check**: not yet compared with the upstream tracker and recent commits.
- **to report**: checked, not known upstream, and still in the latest code.
  The owner approves each report before it is posted.
- **known**: already reported or fixed upstream; link it.
- **reported**: we reported it; link it.
- **fixed in X**: an upstream release fixes it; remove our workaround when
  we move to that release.
- **withdrawn**: not a bug after all; kept so the mistake isn't repeated.

Line numbers refer to the version and commit named in each section.

**Checked on 2026-12-07** against each project's issues and pull requests
and its main branch: coreMQTT `1d2a3ea` (2026-11-24), corePKCS11 `2dca34e`
(2026-06-29), and the Mbed TLS 4.1.2 and 4.3.0 sources.

## coreMQTT 5.0.2

Commit `04845c6a8e5f9cf2d232f1c6e80baeb81302e690`
(https://github.com/FreeRTOS/coreMQTT). Found by PoC-2
(poc/mqtt-event-loop, findings 1 and 2; architecture R-10). 5.0.2 is the
latest release.

### UP-1: a missing Request Problem Information is taken as 0, so a valid acknowledgement drops the connection

- **Status:** reported, https://github.com/FreeRTOS/coreMQTT/issues/400 (2026-12-24).
  Main has the same code (`core_mqtt_serializer.c:5459`, `core_mqtt.c:4472`,
  `core_mqtt_serializer.c:899-902`).
- **Spec:** MQTT 5.0, 3.1.2.11.7: if Request Problem Information is absent,
  its value is 1.
- **What happens:** when the CONNECT has a property builder that does not
  contain Request Problem Information, coreMQTT records it as false
  (`core_mqtt_serializer.c:5444` sets `*isRequestProblemInfoSet = false`;
  `core_mqtt.c:4458` stores it in `connectionProperties.requestProblemInfo`).
  `deserializePubAcks()` then rejects any PUBACK, PUBREC, PUBREL or PUBCOMP
  whose remaining length is over 3 with `MQTTBadResponse`
  (`core_mqtt_serializer.c:899-902`), and the connection is dropped.
- **A second problem in the same check:** even when Request Problem
  Information really is 0, the check is too strict. The spec then forbids
  the server only to send a Reason String or User Property; an
  acknowledgement with an empty property list, or with other properties, is
  still valid.
- **To reproduce:** CONNECT with a builder holding only Session Expiry; the
  broker answers a QoS 1 PUBLISH with a PUBACK carrying reason code 0x87
  and an empty property list (6 bytes). Mosquitto happens not to send an
  empty list, but other brokers may.
- **Our workaround:** the client always adds
  `MQTTPropAdd_RequestProbInfo(true)` to its CONNECT
  (`poc/mqtt-event-loop/src/client.c`, `client_init()`).
- **Test:** `test_a_refused_publish_says_why`.

### UP-2: withdrawn

PoC-2 first reported that `MQTT_GetNextPropertyType()` never reads the
property type from the buffer. That was wrong: it does
(`core_mqtt_prop_deserializer.c:403`). It returned `MQTTEndOfProperties`
because the DISCONNECT's property builder had `currentIndex` 0, which is
UP-3. With `currentIndex` set, a test program walks a property list with it
as its documentation shows.

### UP-3: the properties of PUBACK, PUBREC, PUBREL, PUBCOMP and DISCONNECT cannot be read

- **Status:** reported, https://github.com/FreeRTOS/coreMQTT/issues/401 (2026-12-24).
  Main fixed the same bug for SUBACK
  and UNSUBACK in `26587aa` ("Set currentIndex when deserializing
  SUBACK/UNSUBACK properties", 2026-07-01, not yet released), but not for
  these packets: `decodePubAckProperties()` (main
  `core_mqtt_serializer.c:3332-3335`) and `MQTT_DeserializeDisconnect()`
  (main `core_mqtt_serializer.c:6050-6051`).
- **Fix proposed by others:** [#405](https://github.com/FreeRTOS/coreMQTT/pull/405), open on 2026-12-26. Read, not tried.
- **What happens:** the deserializers set the property builder's `pBuffer`
  and `bufferLength` but leave `currentIndex` at 0 (5.0.2:
  `core_mqtt_serializer.c:3323-3324` for the acknowledgements,
  `6034-6035` for DISCONNECT). The `MQTTPropGet_*` functions and
  `MQTT_GetNextPropertyType()` treat `currentIndex` as the end of the
  properties, so they find nothing: a server's Reason String and User
  Properties on a PUBACK, and its Reason String or Server Reference on a
  DISCONNECT, are lost. `deserializeConnackProperties()` and
  `deserializePublishProperties()` set `currentIndex`.
- **To reproduce:** `poc/mqtt-event-loop/probes/reason_strings.c` gives `MQTT_DeserializeAck()` and
  `MQTT_DeserializeDisconnect()` a packet with a Reason String, then calls
  `MQTTPropGet_ReasonString()`. On 5.0.2 it fails for PUBACK, SUBACK and
  DISCONNECT; on main, for PUBACK and DISCONNECT.
- **Our workaround:** `reason_string_json()` gives the getters a copy of the
  builder with `currentIndex = bufferLength` when `currentIndex` is 0.
- **Tests:** `test_a_disconnect_from_the_server_says_why`, and
  `test_a_refused_publish_says_why` with a reason string in the PUBACK.

### UP-6: `MQTT_Status_strerror()` doesn't know two status codes

- **Status:** reported (minor), https://github.com/FreeRTOS/coreMQTT/issues/402 (2026-12-24). Also on main.
- **Fix proposed by others:** [#406](https://github.com/FreeRTOS/coreMQTT/pull/406), open on 2026-12-26. Read, not tried.
- **What happens:** it returns "Invalid MQTT Status code" for
  `MQTTEndOfProperties` and `MQTTEventCallbackFailed`, both members of
  `MQTTStatus_t`. That hid UP-3's real status while PoC-2 looked for it.

### UP-9: a reconnect sends a needless PINGREQ at once

- **Status:** checked on 2026-12-24, not to be reported unless the owner wants
  it: main (`1d2a3ea`) still does it, but it costs one PINGREQ.
  [#287](https://github.com/FreeRTOS/coreMQTT/issues/287) (closed) was the same field, fixed for
  every packet but CONNACK. Found by the core's unit tests (step 3b),
  `core_mqtt.c` lines 1476 and 2522.
- **What happens:** `lastPacketRxTime` is set only when
  `MQTT_ProcessLoop()` handles a packet, never by `MQTT_Connect()`. After a
  reconnect it still holds the last packet of the previous connection, or 0
  on the first. If that is `PACKET_RX_TIMEOUT_MS` (30 s by default) or more
  before now, the first `MQTT_ProcessLoop()` after CONNACK sends a PINGREQ
  although the server has just answered.
- **Our workaround:** the core sets `lastPacketRxTime` to the step's time
  when the connection is up (`src/core/conn.c`).

### UP-10: DISCONNECT with 0x9F, connection rate exceeded, is taken as a bad packet

- **Status:** reported,
  https://github.com/FreeRTOS/coreMQTT/issues/403 (2026-12-24). Main (`1d2a3ea`) still
  refuses it, and no issue mentions it. Found by the core's unit tests
  while testing authorization (2026-12-08), `core_mqtt_serializer.c`,
  `validateDisconnectResponse()`.
- **Fix proposed by others:** [#404](https://github.com/FreeRTOS/coreMQTT/pull/404), open on 2026-12-26: the line our patch adds.
- **What happens:** the switch accepts every reason code MQTT 5 lets a
  server send in DISCONNECT (section 3.14.2.1) but 0x9F, connection rate
  exceeded, although `MQTT_REASON_DISCONNECT_CONNECTION_RATE_EXCEEDED`
  is defined. `MQTT_ProcessLoop()` returns `MQTTBadResponse`, and the
  reason code is lost. CONNACK's 0x9F is accepted.
- **Why it matters:** a server that limits how often a device connects
  says so with 0x9F. The client sees a lost connection and tries again
  after the normal backoff, not the refused delay (CONN-9).
- **Our workaround:** `patches/coremqtt-5.0.2.patch`, the fix, applied by
  `scripts/fetch.sh` (decided by the owner on 2026-12-09): one more `case`
  with the other codes only a server sends. Carried until coreMQTT has it.
- **Test:** `test_each_disconnect_code_waits_as_its_cause_needs`
  (`tests/unit/test_resume.c`) expects the refused delay for 0x9F, so a
  build without the patch fails.

### UP-15: a server's limits outlive its connection

- **Status:** half fixed upstream, the other half reported as
  [FreeRTOS/coreMQTT#397](https://github.com/FreeRTOS/coreMQTT/issues/397)
  (2026-12-22). A fix by someone else is open,
  [#399](https://github.com/FreeRTOS/coreMQTT/pull/399) (2026-12-24). Found by
  the core's unit tests in step 16 (api-design.md, 27a; 2026-12-16),
  `core_mqtt.c` lines 4222 and 4566. Checked on 2026-12-22 against
  coreMQTT's main (`1d2a3ea`, 2026-11-25):
  - **The QoS 1 records: fixed** by `859a919` ("Recompute
    publish-record limits from configured values on each connect",
    2026-07-06), which starts each connect from the counts given to
    `MQTT_InitStatefulQoS()`. Not in a release yet: the latest is
    v5.0.2, of 2026-04-28, the one the client pins.
  - **The server's limits: still there.** `MQTT_InitConnect()` is
    called only from `MQTT_Init()`, and the CONNACK's decoding sets only
    the properties it carries. No issue or pull request on it was
    found before #397.
- **What happens:** `MQTT_Init()` sets the server's limits in
  `connectionProperties` to MQTT's defaults (`MQTT_InitConnect()`), and
  nothing sets them again. A CONNACK changes only the properties it
  carries, so a later CONNACK that leaves one out keeps the value an
  earlier server gave: its Maximum Packet Size, Receive Maximum,
  Maximum QoS, Retain Available, and the wildcard, subscription
  identifier and shared subscription flags. And `MQTT_Connect()` lowers
  `outgoingPublishRecordMaxCount` to the server's Receive Maximum but
  never raises it: one server's Receive Maximum of 1 leaves every later
  connection one QoS 1 publish in flight.
- **Why it matters:** MQTT 5 says a property left out of CONNACK means
  its default (section 3.2.2.3). A device whose next server is set up
  differently, after a failover or a configuration change, keeps the
  last one's limits: publishes refused as too large, QoS 1 or retained
  refused, subscriptions refused, all on a server that allows them.
- **Our workaround:** before each CONNACK is read, the core sets the
  server's limits back to MQTT's defaults and the QoS 1 records back to
  its own count (`iotc_mqttv_server_defaults()`, `src/core/mqtt_api.h`).
- **Test:** `test_a_servers_limits_end_with_its_connection`
  (`tests/unit/test_session.c`) connects to a server with every limit,
  then to one with none, and fails without the workaround.

### UP-20: MQTT_Disconnect() leaves the context connected when the server takes less than a DISCONNECT

- **Status:** found on 2026-12-25 by `test_connack_same.c`, in 5.0.2. Also
  on main (`1d2a3ea`), and reported on 2026-12-26:
  [#407](https://github.com/FreeRTOS/coreMQTT/issues/407), with a fix tried
  there.
- **What happens:** `MQTT_Disconnect()` works out the packet's size first,
  against the server's Maximum Packet Size. If that is 1 or 2, it returns
  `MQTTBadParameter` with `connectStatus` still `MQTTConnected`, and the next
  `MQTT_Connect()` returns `MQTTStatusConnected`. The application's only way
  out is `MQTT_Init()`, which resets the whole context.
- **Why it matters:** little. No sound server sends such a limit. Up to
  0.6.0 it cost the client one failed attempt after such a connection.
- **Our workaround:** `iotc_mqtt_conn_reset()` (`src/core/mqtt_conn.c`) sets
  the context itself.
- **Test:** `test_a_server_that_takes_almost_nothing_costs_no_later_connection`
  (`tests/unit/test_resume.c`).

### Also worth raising (not bugs)

- coreMQTT 5.x's `MQTT_Connect()`, like 2.x's, waits for CONNACK, so an
  event-loop client has to connect through serialize-and-replay
  (PoC-2, finding 3). A non-blocking connect would remove that.
- The reason string of a refused CONNACK is parsed inside `MQTT_Connect()`
  and not returned to the caller.

## corePKCS11 3.6.4

Commit `ccc78afee1716436cca832dd3d9388ead2ba05b0`
(https://github.com/FreeRTOS/corePKCS11), Mbed TLS port, with Mbed TLS
3.6.8. Found by PoC-1 (poc/pkcs11-signing, finding 11). The client no
longer plans to use corePKCS11 (architecture, D-4), but other FreeRTOS
users do.

### UP-4: `C_Initialize` re-initialises Mbed TLS's global PSA mutexes

- **Status:** reported,
  https://github.com/FreeRTOS/corePKCS11/issues/221 (2026-12-24). Main
  has the same code (`core_pkcs11_mbedtls.c:480-482`).
- **What happens:** for Mbed TLS 3.6.3 and later, `C_Initialize` calls
  `mbedtls_mutex_init()` on `mbedtls_threading_key_slot_mutex`,
  `mbedtls_threading_psa_globaldata_mutex` and
  `mbedtls_threading_psa_rngdata_mutex`
  (`source/portable/mbedtls/core_pkcs11_mbedtls.c:479-482`). Mbed TLS has
  already created them in `mbedtls_threading_set_alt()`, so the old mutexes
  leak (3 FreeRTOS mutexes, about 240 bytes of heap, per `C_Initialize`),
  and if another task is using PSA at that moment it races.
- **Our workaround:** open the token once per boot, before
  `psa_crypto_init()`.
- **Test:** `test_firmware_connects_with_its_idevid` (fw-3.6) counts the
  leaked mutexes.

**Known:** corePKCS11 does not support Mbed TLS 4
([corePKCS11#213](https://github.com/FreeRTOS/corePKCS11/issues/213), open
since January 2026).

PoC-1 finding 10 lists further ways in which this port differs from a
standard PKCS#11 token (objects found by label alone, an empty
`C_GetTokenInfo`, `C_Login` accepting any PIN, a strict `CKA_EC_POINT`
size). Those are design limits rather than bugs, but worth raising together
with UP-4.

## Mbed TLS

### UP-5: no `sign_hash` dispatch for out-of-tree opaque drivers

- **Status:** known, as a documented limitation: TF-PSA-Crypto's
  `docs/psa-driver-example-and-guide.md` says that for operations without
  generated dispatch, "developers will have to manually edit the driver
  dispatch layer". No issue asks for `sign_hash`. A feature request is
  optional. Related:
  [TF-PSA-Crypto#763](https://github.com/Mbed-TLS/TF-PSA-Crypto/issues/763),
  other bugs in the same templates for custom opaque drivers.
- **What happens:** Mbed TLS 3.6, 4.1 and 4.3 do not generate the driver
  wrapper's `sign_hash` and key buffer size entry points for an opaque
  driver outside the tree, so PoC-1 carries a small patch
  (`poc/pkcs11-signing/patches/`). PoC-1, finding 1.

### UP-8: restartable ECC doesn't split ECDHE, and its description is out of date

- **Status:** known, for ECDHE: Mbed TLS's description of
  `MBEDTLS_ECP_RESTARTABLE` (TF-PSA-Crypto's `crypto_config.h`) calls it a
  temporary limitation and cites
  [mbedtls#9784](https://github.com/Mbed-TLS/mbedtls/issues/9784) and
  [mbedtls#9817](https://github.com/Mbed-TLS/mbedtls/issues/9817). The
  description, out of date on main too (`feec5b0099`), is reported:
  [TF-PSA-Crypto#1054](https://github.com/Mbed-TLS/TF-PSA-Crypto/issues/1054)
  (2026-12-26).
- **What happens:** in Mbed TLS 4.1.2, a TLS 1.2 ECDHE-ECDSA client checks
  the server's chain and ServerKeyExchange signature in steps, but makes
  the ECDHE key pair and shared secret in one call each, although
  TF-PSA-Crypto offers `psa_generate_key_iop_*()` and
  `psa_key_agreement_iop_*()`. TLS 1.3 is not split at all. The same
  description says the restartable operations in PK, X.509 and TLS don't
  use PSA, but 4.1's `pk_wrap.c` runs them through PSA's interruptible
  verify (`psa_verify_hash_start()`).
- **Why it matters:** ECDHE becomes the longest step, about four fifths of
  the chain check's, so restartable ECC shortens the longest step by only
  about a fifth (R-8, EVT-4).
- **Test:** `poc/spike`, finding 14: `test_restartable_ecc_splits_the_chain_check`
  (firmware) and `tests/test_restartable_ecc.py` (Linux).

### UP-16: the pool's blocks are aligned for a 32-bit device only

- **Status:** reported on 2026-12-24 by email to
  mbed-tls-security@lists.trustedfirmware.org, as TF-PSA-Crypto asks for
  what a memory checker reports. `platform/memory_buffer_alloc.c` is in
  that project now. Found by the sanitizer build's unit
  tests (docs/test-strategy.md, section 6; 2026-12-22). Checked on
  2026-12-22 against TF-PSA-Crypto's main (`feec5b0099`): the default is
  still 4, and no issue or pull request names it. The closest,
  [TF-PSA-Crypto#743](https://github.com/Mbed-TLS/TF-PSA-Crypto/pull/743)
  (merged), silences `-Wcast-align` on the same casts as
  "alignment-safe at runtime", which holds only when
  `MBEDTLS_MEMORY_ALIGN_MULTIPLE` covers the header's alignment.
- **What happens:** `memory_buffer_alloc.h` defaults
  `MBEDTLS_MEMORY_ALIGN_MULTIPLE` to 4. Each block's header holds
  `size_t`s and pointers, and the block after it whatever Mbed TLS keeps
  there, 64-bit big-number limbs among them. On a 64-bit target, any
  request whose rounded size is 4 more than a multiple of 8 leaves the
  next header, and every block after it, 4 bytes off its alignment: the
  first `mbedtls_calloc(1, 12)` does. The undefined behaviour sanitizer
  stops at `memory_buffer_alloc.c` line 301 (`new->size = ...`).
  x86-64 and AArch64 accept misaligned ordinary loads, so nothing has
  failed outright, but it is undefined behaviour that a compiler may turn
  into instructions that assume the alignment.
- **Our workaround:** `src/tls/config/trim/tf-psa-crypto-user.h` sets
  it to 8 on 64-bit builds; 32-bit devices keep 4.
- **Proposed upstream:** default it to the platform's largest alignment
  (`sizeof(void *)` at least, or `_Alignof(max_align_t)` with C11), or
  refuse a smaller value at build time with a static assertion.
- **Test:** `scripts/check.sh sanitizers` (`test_identity`, `test_tls`),
  and a stand-alone program in the report.

### UP-19: a TLS 1.3 server's answer to max_fragment_length is refused

- **Status:** reported, https://github.com/Mbed-TLS/mbedtls/issues/11161
  (2026-12-24). Checked then: development (`597f393055`),
  `mbedtls-4.1` (`1ecd682e5f`) and `mbedtls-3.6` (`7405a0a8a0`) have the
  same code, and no other issue names it.
  [mbedtls#10099](https://github.com/Mbed-TLS/mbedtls/issues/10099) asks
  for proper support of smaller records in general.
- **Fix proposed by others:** [#11163](https://github.com/Mbed-TLS/mbedtls/pull/11163), open on 2026-12-26: the call proposed below.
- **What happens:** a client that offers TLS 1.2 and 1.3, the default, and
  has called `mbedtls_ssl_conf_max_frag_len()` sends the extension
  `max_fragment_length`. A TLS 1.3 server that honours it, such as OpenSSL,
  answers in EncryptedExtensions. The client refuses the answer as one it
  never asked for: `MBEDTLS_ERR_SSL_UNSUPPORTED_EXTENSION` (-0x7500), and
  the alert `unsupported_extension`. The connection can't be made.
- **Why:** `ssl_write_max_fragment_length_ext()` (`ssl_tls12_client.c`)
  doesn't call `mbedtls_ssl_tls13_set_hs_sent_ext_mask()`, as the other
  extensions' writers do.
- **Our workaround:** `IOTC_TLS_SMALL_RECORDS`, the only build that asks,
  offers TLS 1.2 only.
- **Proposed upstream:** that one call. Tried with Mbed TLS's own
  `ssl_client2` on development, and with this client on 4.1.2: both then
  connect, and OpenSSL and Erlang keep to the size asked for.
- **Test:** `ssl_client2 max_frag_len=2048` against `openssl s_server`.

## c-ares 1.34.9

Tag `v1.34.9` (commit `bc91829cce983a35ec01f5dbc05465858a3df469`,
https://github.com/c-ares/c-ares), as Debian trixie packages it. Found by
the spike (poc/spike, finding 5; architecture D-13).

### UP-7: every lookup allocates 128 KiB for one read buffer

- **Status:** reported as a question,
  https://github.com/c-ares/c-ares/issues/1578 (2026-12-24). Main (`68d2983`)
  still does it, measured there at 131,072 bytes, and no issue mentions it. It may be a deliberate trade-off rather than a bug; it is a
  question to ask, with a smaller read size as the suggestion.
- **What happens:** `read_conn_packets()` (`src/lib/ares_process.c:562`)
  asks the connection's input buffer for room for a whole 65,535-byte
  datagram before each read, plus a 2-byte length prefix for UDP.
  `ares_buf_ensure_space()` (`src/lib/str/ares_buf.c:138`) adds 1 for a
  terminator and grows the buffer by doubling, so the request becomes one
  131,072-byte allocation. It is freed when the lookup's connection closes.
- **Measured:** with a counting allocator given to `ares_library_init_mem()`,
  c-ares holds 2.9 KB after `ares_init_options()` and 3.9 KB between
  lookups, but peaks at 137.5 KB during each lookup. The largest single
  allocation is 131,072 bytes. A UDP answer is at most 512 bytes without
  EDNS, and c-ares's own EDNS buffer size default is 1,232 bytes.
- **Why it matters:** D-13 assumes c-ares can run on small Linux devices with
  a bounded allocator from the PAL (MEM-3). A pool that small can't give
  128 KiB, and on any device it is the client's largest allocation, made
  before every connection.
- **To investigate:**
  - whether the read size could follow the EDNS buffer size for UDP, and
    grow only for TCP;
  - whether a socket-function override (`ares_set_socket_functions_ex()`)
    or an option bounds it today;
  - whether newer c-ares releases changed it.
- **Test:** `poc/spike`: the `dns_heap_peak` and `dns_heap_largest` fields
  of `loop.stats` after `test_looks_the_name_up_and_connects`.

## FreeRTOS-Plus-TCP V4.4.2

Release V4.4.2 (https://github.com/FreeRTOS/FreeRTOS-Plus-TCP), with
`ipconfigDNS_USE_CALLBACKS`. Found by the FreeRTOS PAL's tests in QEMU
(step 7b, `firmware/test_pal.c`).

### UP-11: a lookup with a callback loses an answer that comes quickly

- **Status:** reported,
  https://github.com/FreeRTOS/FreeRTOS-Plus-TCP/issues/1417 (2026-12-24). Main (`27ee721`, after V4.4.3)
  has the same steps, and no issue mentions it. Found by reading the code
  after the PAL's tests failed now and then.
- **Fix proposed by others:** [#1438](https://github.com/FreeRTOS/FreeRTOS-Plus-TCP/pull/1438), open on 2026-12-26. Tried here
  on 4.4.2 in QEMU, and said so there: of 19,999 answers, 43 were lost
  without it and none with it.
- **What happens:** `FreeRTOS_gethostbyname_a()` with a callback sends the
  query from a socket of its own and closes it at once
  (`prvGetHostByName()`, `source/FreeRTOS_DNS.c`: `DNS_CreateSocket()`,
  `prvGetHostByNameOp()` with a read timeout of 0, `DNS_CloseSocket()`).
  An answer that arrives after the close has no socket, and
  `xProcessReceivedUDPPacket_IPv4()` gives it to `xDNSHandlePacket()`,
  which calls the callback. An answer that arrives before the close is
  queued on the socket and freed with it: the callback is called only when
  the lookup times out, with no address. Plus-TCP sends no second query.
- **Measured:** in QEMU, whose user network answers within a millisecond
  or so: 2 of the 30 lookups with an answer in 10 runs of `test_pal.py`
  lost it, and needed a second query.
- **Why it matters:** a lookup that should take milliseconds takes the
  whole timeout and then fails; on a fast local network, often.
- **Our workaround:** the PAL tries again itself (`pal/freertos/resolver.c`,
  `dns_tries`, 3 by default), as c-ares does for the Linux PAL. That
  costs a try's timeout when an answer is lost.
- **Test:** `firmware/test_pal.c`'s lookups, which `test_pal.py` runs with
  a 500 ms try; the journal's `dns.query` records show the second query.

### UP-12: a lookup with a callback doesn't call it for a negative answer

- **Status:** reported (minor),
  https://github.com/FreeRTOS/FreeRTOS-Plus-TCP/issues/1418 (2026-12-24). Main (`27ee721`) has the
  same code, and no issue mentions it.
- **Fix proposed by others:** [#1437](https://github.com/FreeRTOS/FreeRTOS-Plus-TCP/pull/1437), open on 2026-12-26. Tried here
  on 4.4.2 in QEMU, and said so there: 40 lookups of an unknown name took
  20 s without it and 0.04 s with it.
- **What happens:** `DNS_ParseDNSReply()` (`source/FreeRTOS_DNS_Parser.c`)
  calls the callback only for an answer record it can use. An answer with
  NXDOMAIN, or with no address, reaches no callback, so the caller learns
  that the name doesn't exist only when the lookup times out.
- **Our workaround:** none needed: the lookup fails after the last try's
  timeout, as the client's own resolve timeout would have it
  (`test_an_unknown_name_fails`).

### UP-18: the MPS2 network driver takes a word of the next frame

- **Status:** reported,
  https://github.com/FreeRTOS/FreeRTOS-Plus-TCP/issues/1416 (2026-12-24).
  In the main branch too.
- **What happens:** `empty_rx_fifo()`
  (`source/portable/NetworkInterface/MPS2_AN385/ether_lan9118/smsc9220_eth_drv.c`)
  reads the whole words of a frame, and then always one more for the bytes
  that are left, also when none are. When the length, with its checksum, is
  a multiple of four and the next frame is already in the card's buffer,
  that read takes the next frame's first word. The next frame then arrives
  shifted by four bytes, and the stack drops it. A TCP acknowledgement
  without data is such a frame: 64 bytes.
- **Measured:** in QEMU 10.0, four downloads of an update, each in a
  container with half a processor: the server repeated 13 of about 3,460
  frames with data, after 1.1 to 1.5 s each. With the fix, none of about
  3,430.
- **Why it matters:** only for this driver, so for our tests and not for a
  product: the firmware's update tests ran out of time in CI.
- **Our workaround:** `patches/freertos-plus-tcp-4.4.2.patch`, the fix,
  applied by `scripts/fetch.sh`: the last read only when bytes are left.
- **Test:** none that fails each time without the fix, as it depends on
  timing. `test_pieces_lost_late_repeated_and_wrong`
  (`tests/firmware/test_update.py`) sends five messages at once, which
  makes it likely; QEMU's `filter-dump` shows the repeated frames.

## LittleFS v2.11.3

Tag `v2.11.3` (https://github.com/littlefs-project/littlefs). Found by
step 14's host tests (`tests/unit/test_store_lfs.c`; api-design.md,
section 24.6, which has the traces). 2.11.3 is the version
`scripts/fetch.sh` pins.

### UP-13: a failed commit leaves the program cache dirty

- **Status:** known (2026-12-24): [#760](https://github.com/littlefs-project/littlefs/issues/760), open since 2022. A fix
  is open, [#1257](https://github.com/littlefs-project/littlefs/pull/1257). Upstream's advice is our
  workaround: unmount and mount after an error. That also avoids
  [#1229](https://github.com/littlefs-project/littlefs/issues/1229), where a retry after a failed rename
  can delete another file.
- **What happens:** when `lfs_file_close` fails with `LFS_ERR_NOSPC`,
  `lfs->pcache` still holds the failed commit's row. The next program
  fails `LFS_ASSERT(pcache->block == LFS_BLOCK_NULL)` in `lfs_bd_prog`
  (`lfs.c:263`); with asserts off, as in firmware, it goes on with the
  stale cache, and a row can be lost or mixed into another without an
  error.
- **Workaround:** `iotc_store_lfs.c` unmounts and mounts again after any
  error in a write, a rename or a remove.

### UP-14: a pending move hides the entry after the moved one

- **Status:** known (2026-12-24): [#1227](https://github.com/littlefs-project/littlefs/issues/1227), open. Fixes are open,
  [#1232](https://github.com/littlefs-project/littlefs/pull/1232) and [#1233](https://github.com/littlefs-project/littlefs/pull/1233). A fault since
  v2.9.1.
- **What happens:** a rename across metadata pairs records a pending move
  in its first commit. If the power goes before the second, the move is
  left pending, naming the right entry; but until a write completes it,
  a lookup in the old pair misses the entry after the moved one, which
  is on the flash all the time. As the trace reads, `lfs_dir_fetchmatch`
  shifts the match's id down past the moved one, and `lfs_dir_getslice`
  then takes the shifted id for the moved one.
- **Workaround:** `iotc_store_lfs.c` calls `lfs_fs_mkconsistent()` after
  each mount, before anything reads.

## MCUboot 2.5.2

Commit `8465473a2e3b0f07de46d62447b87538675e2065`
(https://github.com/mcu-tools/mcuboot). Found by the FreeRTOS update's
power cuts ([api-design.md](api-design.md), section 40.14).

### UP-17: a power cut in the note of a trial's first start takes away the way back

- **Status:** reported on 2026-12-23, https://github.com/mcu-tools/mcuboot/issues/3066.
- **What happens:** with `MCUBOOT_DIRECT_XIP_REVERT`, MCUboot writes `copy_done`
  before it starts an image for the first time, and goes back at the next start
  if the image isn't confirmed. If the power is cut in that write, the flag can be neither
  blank nor set (`BOOT_FLAG_BAD`). MCUboot then tries to write it again. Flash that
  programs a row only once refuses, and MCUboot starts the image all the same, at every start.
  An image that doesn't work is never replaced by the old one. The same follows if
  the row looks blank but can't be written.
- **Seen on** our emulated flash and in MCUboot's own simulator, in its main of 2026-12-23 (`c06775a7`) too. Not yet on hardware.
- **Workaround:** `end_trial_without_note()` in `firmware/bootloader/main.c` checks the note after MCUboot has
  chosen. Without it, it erases the last page of the image and restarts, so the old version starts.
- **Tests:** `test_a_power_cut_at_any_write_of_the_boot_loader` and
  `test_a_trial_whose_note_can_not_be_written_is_over` (`tests/firmware/test_bootloader.py`).
