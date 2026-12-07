# Upstream issues

Bugs and shortcomings that the PoCs found in our dependencies. We want those
dependencies to be of high quality, so each entry is to be checked against
the project's issue tracker and, if it is not known yet, reported there.

Status values:

- **to check**: not yet compared with the upstream tracker and recent commits.
- **known**: already reported or fixed upstream; link it.
- **reported**: we reported it; link it.
- **fixed in X**: an upstream release fixes it; remove our workaround when
  we move to that release.

Line numbers refer to the version and commit named in each section.

## coreMQTT 5.0.2

Commit `04845c6a8e5f9cf2d232f1c6e80baeb81302e690`
(https://github.com/FreeRTOS/coreMQTT). Found by PoC-2
(poc/mqtt-event-loop, findings 1 and 2; architecture R-10).

### UP-1: a missing Request Problem Information is taken as 0, so a valid acknowledgement drops the connection

- **Status:** to check.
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

### UP-2: `MQTT_GetNextPropertyType()` never reads the type from the buffer

- **Status:** to check.
- **What happens:** `MQTT_GetNextPropertyType()`
  (`core_mqtt_prop_deserializer.c:386`) checks its parameters and then only
  validates the value the caller passed in `*property`; it never reads the
  property identifier at `pBuffer[*currentIndex]`. The loop its
  documentation shows (get the next type, then call the matching
  `MQTTPropGet_*`) therefore cannot walk a property list.
- **Our workaround:** the client reads the identifier byte itself
  (`reason_string_json()` in `poc/mqtt-event-loop/src/client.c`).
- **Test:** `test_a_disconnect_from_the_server_says_why`.

### UP-3: a DISCONNECT's properties cannot be read

- **Status:** to check.
- **What happens:** `MQTT_DeserializeDisconnect()` sets the property
  builder's `pBuffer` and `bufferLength` (`core_mqtt_serializer.c:6034-6035`)
  but leaves `currentIndex` at 0. The `MQTTPropGet_*` functions treat
  `currentIndex` as the end of the properties, so every one of them finds
  nothing: a server's Reason String or Server Reference on DISCONNECT is
  lost. The acknowledgements set both fields, so this looks like an
  oversight in the DISCONNECT path only.
- **Our workaround:** `reason_string_json()` gives the getters a copy of the
  builder with `currentIndex = bufferLength` when `currentIndex` is 0.
- **Test:** `test_a_disconnect_from_the_server_says_why`.

### Also worth raising (not bugs)

- coreMQTT 5.x's `MQTT_Connect()`, like 2.x's, waits for CONNACK, so an
  event-loop client has to connect through serialize-and-replay
  (PoC-2, finding 3). A non-blocking connect would remove that.
- The reason string of a refused CONNACK is parsed inside `MQTT_Connect()`
  and not returned to the caller.

## corePKCS11 3.6.4

Commit `ccc78afee1716436cca832dd3d9388ead2ba05b0`
(https://github.com/FreeRTOS/corePKCS11), Mbed TLS port, with Mbed TLS
3.6.8. Found by PoC-1 (poc/pkcs11-signing, finding 11).

### UP-4: `C_Initialize` re-initialises Mbed TLS's global PSA mutexes

- **Status:** to check.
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

PoC-1 finding 10 lists further ways in which this port differs from a
standard PKCS#11 token (objects found by label alone, an empty
`C_GetTokenInfo`, `C_Login` accepting any PIN, a strict `CKA_EC_POINT`
size). Those are design limits rather than bugs, but worth raising together
with UP-4.

## Mbed TLS

### UP-5: no `sign_hash` dispatch for out-of-tree opaque drivers

- **Status:** to check (a feature request, not a bug).
- **What happens:** Mbed TLS 3.6, 4.1 and 4.3 do not generate the driver wrapper
  entry points for an opaque driver outside the tree, so PoC-1 carries a
  small patch (`poc/pkcs11-signing/patches/`). PoC-1, finding 1.
