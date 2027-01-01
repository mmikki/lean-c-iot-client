# Requirements

Status: **accepted as the working baseline** on 2026-12-07, after PoC-1
and PoC-2. The open questions in section 9 keep their working assumptions
until they are answered. The project owner reviewed the first draft on
2026-12-07 and decided:
- Client certificate authentication through a PKCS#11-style API (ID-1).
- An IEEE 802.1AR IDevID as the device certificate, used directly for every
  connection (ID-2, Q-3).
- A strict event-loop design as the goal (section 4.8). It is reconsidered
  only if measurements show it cannot be met.
- A modular solution, delivered as a library by default (Q-4).
- AWS IoT Core as one target, with just-in-time registration (CLOUD-5).
- MQTT 5 as the default, with MQTT 3.1.1 as a build option (MQTT-1,
  MQTT-2, Q-7). Decided after PoC-2.
- Mbed TLS 4.1 LTS (architecture, D-4). Decided after PoC-1.
- Registration and configuration as an optional module, with authorization
  tied to the IDevID's serial number (section 4.10, CONN-9, CLOUD-6),
  decided on 2026-12-08 from the plan in [client-plan.md](client-plan.md).
- After the spike, on 2026-12-08: the default Mbed TLS configuration and no
  restartable ECC (architecture, D-15 and D-16), MEM-2 measured in MEM-1's
  configuration without the C library (Q-11), the memory budget (section 5),
  and the certificate fit check (ID-12).
- Dedicated proofs of concept for PKCS#11 signing in Mbed TLS, and for
  coreMQTT in the strict event loop (section 6).
- The reference devices in section 7, starting with the ones
  tiny-test-harness can run (Q-5).
- On 2026-12-10: forwarding as a later optional module, Linux only and
  both ways, with the QoS policy and the stall rules of section 4.11; and
  on 2026-12-11, its rules configured remotely (FWD-25), and, after
  PoC-3 and the comparison with Mosquitto's bridge, to build it (Q-12).

Requirements with origin **R** record these decisions. The rest are still
proposals.

See [architecture.md](architecture.md) for how the client is designed.

## 1. Purpose

The project builds a small MQTT client, written in C, that connects a device
to a cloud IoT service, such as AWS IoT Core, over mutual TLS. The same code
runs on embedded Linux and on FreeRTOS microcontrollers. The device proves
its identity with the certificate its manufacturer installed (an IEEE
802.1AR IDevID), and its private key never leaves the key store.

Example: a sensor boots, connects to AWS IoT Core with its IDevID, publishes
a reading every minute with QoS 1, and accepts commands on a topic of its
own. If the network drops, it reconnects with a growing, randomised delay
and resends the messages the service had not yet acknowledged. On a
Cortex-M with 256 KiB of RAM, the whole client, TLS included, uses only a
small, fixed part of it.

The project's central assumption is that **existing, well-tested libraries
(coreMQTT and Mbed TLS) can be joined by a thin, OS-independent core into a
client that is smaller and easier to port than the vendors' SDKs, without
losing their quality**. Section 6 says how to check that assumption before
building much.

### In scope

- An MQTT client library over TLS with client certificate authentication.
- Connection management: connecting, keep-alive, reconnecting with backoff,
  and sessions.
- Device identity from an IDevID, with the private key behind a PKCS#11
  interface.
- Platform layers for Linux and FreeRTOS.
- An optional module for registration with the cloud (section 4.10).
- An optional module, for Linux, that forwards messages between a local
  broker and the cloud (section 4.11; built after Q-12's comparison).
- Configuration from the cloud, as an optional module beside
  registration: the reconciled model (section 4.12), the default, in
  which the device and the cloud agree on each domain's content by its
  hash and counts, with local edits and their audit, kept across a
  restart where the platform has storage; and the simple model (section
  4.10), kept for teaching and not deployed.
- A small reference application per platform, used for tests and as an
  example.
- Tests, including system tests with
  [tiny-test-harness](https://github.com/mmikki/tiny-test-harness).

### Out of scope (first version)

- Cloud-specific services: AWS Device Shadow, Jobs, Fleet Provisioning, and
  Azure Device Twins. The design keeps room for them as optional modules
  (CLOUD-4).
- Firmware updates (OTA).
- Creating or provisioning the IDevID. The manufacturer does that. The
  client only uses it.
- An LDevID (an operator-issued certificate), until there is a concrete need
  for a second identity. See Q-3 and ID-8.
- HTTP, CoAP, WebSockets, and MQTT over QUIC.
- Storing unsent messages across a reboot.
- Other RTOSes, such as Zephyr. The platform layer keeps the option open
  (PAL-5).
- A Linux daemon that other local programs send data through. The client is
  a library by default. A daemon can be built on it if a need justifies one
  (Q-4).

## 2. Terms

| Term | Meaning |
|---|---|
| Client | The library this project builds, together with its platform layer. |
| Application | The code that uses the client: it publishes data and handles commands. |
| Core | The OS-independent part of the client: connection state, sessions, timers and the public API. |
| PAL | Platform abstraction layer: sockets, time, waiting, randomness and logging for one OS. |
| Cloud service | The MQTT server the client connects to, such as AWS IoT Core, Azure IoT Hub or Mosquitto. |
| IDevID | Initial device identifier (IEEE 802.1AR): a certificate and private key the manufacturer installs. It stays valid for the device's whole life and cannot be changed. |
| LDevID | Locally significant device identifier (IEEE 802.1AR): a certificate and key that the operator issues to the device later, usually after checking its IDevID. |
| Token | The PKCS#11 key store that holds the private key: a secure element, a TPM, a TrustZone service or, in tests, SoftHSM2. |
| Command | A message that asks the device to do something once, as part of its work, such as to open a valve. It never reaches a held device (REG-15; cloud-guide.md, section 7). |
| Maintenance | A message that asks the device to do something to itself, so that it is fit to work, such as a software update or a restart. It reaches a held device too, if the application asks for it (REG-15). |
| Registration | The message a device sends the cloud on each connection to say what it is, and the cloud's acknowledgement that it has stored it (section 4.10). |
| Configuration domain | One part of the device's configuration that the cloud sets on its own, such as `debug` or `mqtt`. In the simple model (section 4.10): a name, a version and a JSON object. |
| Reconciled domain | One part of the device's configuration in the reconciliation model (section 4.12): a name, a schema version, and a content in deterministic CBOR, with two counts, the cloud's changes `n` and the local edits `e`. |
| Local edit | A change to a reconciled domain made on the device, such as by a technician's tool, under a licence the device verifies. |
| d2c, c2d | Device to cloud and cloud to device: the first level of the device's topics. |
| Reference device | A board or emulator on which the project builds, measures and tests the client. |

## 3. How to read the requirements

The same rules as in tiny-test-harness.

**Priority:** **M** (must, needed for the first useful version), **S**
(should, important but can come later), **C** (could, only for a concrete
need).

**Origin:** **B** stated in the project brief, **P** proposed while
drafting, **R** decided by the project owner.

IDs are permanent. If a requirement is dropped, its ID is not reused.

**Status:** **Done** (built, and shown by the evidence), **Partial** (part
of it is built; the evidence says what is missing), **Open** (not started:
the remaining *should* and *could* items), **Postponed** (waiting on
something outside the project: the AWS IoT Core tests of the spike's
milestone 3, or the hardware reference devices).

**Evidence:** the tests, checks or documents that show it. Checked on
2026-12-24.

## 4. Functional requirements

### 4.1 Platforms

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| PAL-1 | M | B | The client runs on Linux and on FreeRTOS. | Done | The Linux build and the FreeRTOS firmware in QEMU (`check.sh`) |
| PAL-2 | M | B | The core includes no OS headers (no POSIX, no FreeRTOS). It reaches the OS only through the PAL. | Done | `pal/include/iotc_pal.h`: the core builds unchanged for both PALs |
| PAL-3 | M | B | The PAL provides: a TCP socket (connect, send, receive, close, without blocking the core), a monotonic clock in milliseconds, a wait that returns when the socket is readable, a deadline passes or another task wakes the client, a source of random bytes for TLS, and log output. | Done | `iotc_pal.h`, `pal/linux/`, `pal/freertos/` |
| PAL-4 | M | P | On FreeRTOS, the PAL works with at least one TCP/IP stack: lwIP or FreeRTOS-Plus-TCP (Q-6). | Done | FreeRTOS-Plus-TCP in QEMU (`tests/firmware/`) |
| PAL-5 | S | P | A new platform, such as Zephyr or bare metal, needs only a new PAL, not changes to the core. | Open | No third PAL yet |
| PAL-6 | M | P | The PAL is small enough to write in a day: the target is under 500 lines for each platform, excluding the TCP/IP stack. Counted are the PAL's own files, for the functions the contract requires. Not counted: a board's flash areas, the test builds' entropy source, and optional features a platform can leave out, such as Linux's HTTP CONNECT proxy (CONN-8) and storage (CFG-6). | Done | Lines of code without comments, 2026-12-11: Linux 485 for the contract, plus 273 for the proxy (`proxy.c` and its hooks); FreeRTOS 444 |

### 4.2 Connection

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| CONN-1 | M | B | Connect to a configured host name and port, resolving the name through the PAL. | Done | `test_connect.c`, `test_connection.py` |
| CONN-2 | M | P | Keep the connection alive with MQTT keep-alive, and treat a missing PINGRESP as a lost connection. The server can shorten the keep-alive, but not lengthen it or turn it off: how soon a dead connection is found is the device's to say. | Done | `test_session.c`, `test_messages.py`, `test_hostile_server.py` |
| CONN-3 | M | B | After a lost or failed connection, reconnect with exponential backoff and random jitter, up to a configured maximum delay. The delay resets after a connection stays up for a configured time. | Done | `test_connect.c`, `test_resume.c`, `test_ref.py` |
| CONN-4 | M | P | Every step has a time limit: DNS, TCP connect, TLS handshake, CONNACK, SUBACK and PUBACK. | Done | `test_connect.c`, `test_session.c` |
| CONN-5 | M | P | The application can see the connection state, and is told when it changes and why: for example, a TLS failure, a refused CONNECT or a lost connection. | Done | `test_connect.c`, `test_connection.py` |
| CONN-6 | M | P | The application can disconnect cleanly, and the client then sends DISCONNECT. | Done | `test_resume.c`, `test_messages.py` |
| CONN-7 | S | P | Connect over port 443 with the ALPN name the cloud service needs, such as `x-amzn-mqtt-ca` for AWS IoT Core, for networks that allow only HTTPS. | Done | `test_tls.c` |
| CONN-8 | S | P | Connect through an HTTP CONNECT proxy on Linux. | Done | `pal/linux/proxy.c`; `test_connection.py`: through a proxy, with Basic credentials never logged, and refused |
| CONN-9 | M | R | A refused operation is reported to the application with its reason code and reason string: a refused subscription (SUBACK 0x87 or 0x80), a refused publish, or a disconnect that follows one. The client then doesn't reconnect at once: it backs off as after a refused connection, so a device that isn't allowed something never loops at the cloud's cost. A DISCONNECT for an administrative action (0x98, a kick) isn't a refusal: the cloud kicks to apply a hold or a release, and a deauthorized device is refused at its next CONNACK (cloud guide, section 5). | Done | `test_resume.c`, `test_connection.py`, `test_messages.py`; with MQTT 3.1.1, repeated closes soon after CONNACK count as refused (architecture, R-17) |
| CONN-10 | M | R | A refused device backs off gracefully, so that a device the cloud has shut out, such as one lost in the field, costs the cloud and itself next to nothing. A fatal TLS alert about the client's certificate or access counts as a refusal (CONN-9). The refused delay grows with each refusal in a row, with jitter, up to a maximum the integrator sets, and starts again after an accepted connection or a restart. Whatever the integrator or the cloud sets, a refused device tries again within 24 hours: shutting a device out is never irreversible (cloud-guide.md, section 8). A TLS refusal never counts as a failure of the `mqtt` domain's content, so it never makes the device fall back (RCN-22). | Done | The TLS refusals: `test_tls.c`, `test_connection.py`, firmware `test_ref.py`. The growing delay and its limits: `test_resume.c`, `test_modules.c`, `test_recon.c`, `test_cfg_simple.c`. A run of refusals, then let in again, on Mosquitto and EMQX, and a revoked device on Mosquitto: `test_connection.py` (api-design.md, section 28; cloud-interop.md, question 11) |
| CONN-11 | M | R | A server can't move the device. A Server Reference, in a CONNACK or a DISCONNECT, is never followed: the device reconnects only to the host the integrator configured, with the trust configured, after the normal backoff, and logs once that a reference was given (`mqtt.server_reference`), without its text, which is the server's. Following one would let whoever runs a server, or takes it over, send the device to another host, with its identity, its control and its data; any support for it needs a security design of its own first (cloud-interop.md, question 6). | Done | `test_resume.c`, `test_connection.py` |

### 4.3 MQTT

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| MQTT-1 | M | R | Support MQTT 5.0, the default. Report the server's reason codes and reason strings to the application, for refused connections, refused messages and disconnects (CONN-5). | Done | `test_resume.c`, `test_messages.py` |
| MQTT-2 | M | R | Support MQTT 3.1.1 as a build-time option, for servers without MQTT 5. It uses coreMQTT 2.3.x, because coreMQTT 5.x speaks only MQTT 5 (PoC-2). | Done | The `gcc311` preset: unit and system tests (`check.sh`) |
| MQTT-3 | M | P | Publish with QoS 0 and 1. QoS 2 is not needed: AWS IoT Core does not support it. | Done | `test_session.c`, `test_messages.py` |
| MQTT-4 | M | P | Subscribe and unsubscribe with QoS 0 and 1, and deliver received messages to a handler for each topic filter, wildcards included. | Done | `test_session.c` |
| MQTT-5 | M | P | Keep a fixed, configured number of unacknowledged QoS 1 messages. When the limit is reached, a publish fails at once with a clear error. It never blocks and never drops a message silently. | Done | `test_resume.c`, `test_session.c` |
| MQTT-6 | M | P | After reconnecting to a persistent session, resend unacknowledged QoS 1 messages, with the DUP flag set; the application's wait for the registration (REG-8). If the service has lost the session, the client subscribes again by itself, and logs when every subscription has its answer (`mqtt.resubscribed`; cloud-interop.md, question 10). | Done | `test_reg.c`, `test_resume.c`, `test_session.c` |
| MQTT-7 | M | P | The application chooses a clean or a persistent session. | Done | `test_connect.c`, `test_resume.c` |
| MQTT-8 | M | P | A received message larger than the receive buffer is discarded and reported, and the connection stays up where the protocol allows. At QoS 1 it is acknowledged too, or the server would send it again on each connection, and in the end send nothing else: with MQTT 5 by a PUBACK 0x83, with MQTT 3.1.1 by the only one there is. | Done | `test_connect.c`, `test_session.c`, `test_messages.py`, `test_registration.py` |
| MQTT-9 | S | P | Support the will message and retained messages. | Done | `test_connect.c`, `test_session.c`, `test_messages.py` |
| MQTT-10 | M | P | Check topic names, filters and the client ID against MQTT's rules, and against the cloud profile's limits (CLOUD-2), before sending. | Done | `test_profile.c` |
| MQTT-11 | M | R | A failed publish or subscription says why, by the client's own judgement (`iotc_fail_t`, the event's `why`): gated, disconnected, the send failed, the session lost with it in flight (so it may have arrived), over the server's Maximum Packet Size, or not allowed by the server's CONNACK; and whether it may pass later. The server's own word stays in `server`. Because a server can choose which reason the device sees through its limits: a reason changes only when a module tries again and what it logs, never what it sends, and nothing of it outlives the connection. The client's modules ask again for a subscription over the server's limit, or not allowed by its CONNACK, only on the next connection, said once (cloud-interop.md, question 1). | Done | `test_session.c`, `test_resume.c`, `test_modules.c`: each reason; the event's layout, `tests/abi/event_layout.h`, checked when compiled, for the host and in the firmware build for the Cortex-M4; `test_reg.c`, `test_cfg_simple.c`, `test_recon.c`: a subscription over the server's limit; `test_messages.py` |
| MQTT-12 | M | R | The client limits what the application may publish, in messages and in bytes, with a reserve for bursts, so that a fault can't fill the connection or the server's storage. It is on by default. A message over the limit is refused at once with an error of its own and never taken. The client's own messages (registration, configuration, health, maintenance) aren't limited. The log says when it begins and ends, and the health report has it as a problem. It is against faults, not attackers: the server's limits stay necessary (agreed with the owner on 2026-12-29; api-design.md, section 54). | Done | `test_limit.c`, `test_health.c`, `test_fwd.c`; `test_messages.py` on Mosquitto and EMQX |

### 4.4 TLS

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| TLS-1 | M | B | Use Mbed TLS for TLS: the 4.1 LTS (architecture, D-4). | Done | `test_connection.py` |
| TLS-2 | M | P | Support TLS 1.2. Never offer anything older. | Done | `test_security.py` |
| TLS-3 | S | P | Support TLS 1.3. AWS IoT Core supports it through its TLS 1.3 security policies. | Done | `test_tls.c` |
| TLS-4 | M | P | Always check the server's certificate chain against configured trust anchors, and its name against the host name, or the application's names for it (TLS-12). Release builds cannot turn this off. | Done | `test_tls.c`, `make_tokens.py`, `test_security.py` |
| TLS-5 | M | P | Send the server name (SNI). AWS IoT Core needs it. | Done | `test_tls.c`, `test_connection.py` |
| TLS-6 | M | P | Offer only ECDHE key exchange with AES-GCM, and optionally ChaCha20-Poly1305. The list is set at build time. | Done | `test_security.py` |
| TLS-7 | M | P | Hold several trust anchors, so a cloud service can change its root CA without a firmware update. AWS uses Amazon Root CA 1 (RSA) and Root CA 3 (ECC). | Done | `test_tls.c`, `test_image_cas.py` |
| TLS-8 | M | P | Have a defined policy for certificate dates when the device has no reliable time: for example, accept a time no earlier than the firmware's build date, until SNTP or the network provides one (Q-8). | Done | `test_tls.c` |
| TLS-9 | S | P | Ask the server for smaller TLS records (record_size_limit or max_fragment_length), so the receive buffer can be smaller. Whether AWS IoT Core honours this must be tested (R-3). | Partly: a build option, `IOTC_TLS_SMALL_RECORDS`, off by default, TLS 1.2 only | `test_records.py` and `test_memory.py` on that build (`scripts/memory.sh`), with Mosquitto and EMQX. AWS IoT Core waits for milestone 3 (R-3), TLS 1.3 for UP-19 |
| TLS-10 | C | P | Resume TLS sessions, to shorten reconnects. AWS IoT Core does not support session tickets. | Postponed | Decided by the owner on 2026-12-22: until a cloud the client targets supports resumption and the reconnect times on hardware (PERF-1) show it worth its cost. The Mbed TLS configuration has no session tickets (architecture, D-15); resumption would add code against MEM-2, and keys to protect, and TLS 1.2's resumption gives up forward secrecy. |
| TLS-11 | C | P | Check whether the server's certificate is revoked. | Postponed | Decided by the owner on 2026-12-24: not checked, unless a customer or a regulation asks for it, or the servers must have long-lived certificates. The cloud uses short-lived ones instead (cloud-guide.md, section 2). A revocation list that has expired would keep the device from the cloud that has the new one, whoever controls the network can hold a new one back, and a list takes memory that MEM-1 doesn't have (api-design.md, 28.11). Mbed TLS has no OCSP stapling. |
| TLS-12 | S | R | Accept a server whose certificate has one of several names that the application gives, instead of the host's: for two gateways behind one address, each with a certificate of its own. DNS names only, whole and without wildcards. Without such names, TLS-4 as it is. | Done | `test_tls.c`, `test_security.py`, `test_ref.py` |

### 4.5 Device identity and keys

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| ID-1 | M | R | The client authenticates with a client certificate. It reaches the private key, and reads the certificate, only through a PKCS#11 (Cryptoki) interface. | Done | `test_identity.c`, `test_connection.py` |
| ID-2 | M | R | The certificate is an IEEE 802.1AR IDevID. | Done | The test tokens' IDevIDs (`make_tokens.py`) |
| ID-3 | M | P | The private key never leaves the token. The client asks the token to sign during the TLS handshake, and never reads, copies or exports the key. | Done | `test_tls.c`, `test_token.c`, `test_security.py` |
| ID-4 | M | P | The client never changes or deletes the IDevID's key or certificate. It opens the token read-only. | Done | `test_tls.c`, `test_token.c`, `test_security.py` |
| ID-5 | M | P | Support the key types IEEE 802.1AR-2018 allows for IDevIDs: ECDSA P-256 with SHA-256 (must), ECDSA P-384 with SHA-384 (should), and RSA-2048 with SHA-256 (should). AWS IoT Core accepts all three. | Done | `test_identity.c` |
| ID-6 | M | P | Send the IDevID certificate, and the intermediate CA certificates stored with it, in the TLS handshake. | Partial | The device certificate is sent; the intermediates wait for AWS IoT Core, milestone 3 |
| ID-7 | M | P | Accept the certificate fields 802.1AR uses: a `notAfter` of 99991231235959Z (no expiry), the serial number in the subject, and the HardwareModuleName in subjectAltName. | Done | `make_tokens.py` |
| ID-8 | C | R | If a concrete need for a second identity arises, such as an LDevID, it can be added in the same token without changing the rest of the client. Until then, the client uses only the IDevID (Q-3). | Open | Not needed yet (Q-3) |
| ID-9 | M | P | The client finds the key and certificate by the token's label or ID attributes, set in its configuration. | Done | `test_identity.c` |
| ID-10 | M | R | The client can derive its MQTT client ID from the certificate, for example from the subject serial number, so each device needs no separate setting. | Done | `test_connect.c` |
| ID-11 | M | P | Work with these tokens: SoftHSM2 on Linux in tests; on Linux devices, a TPM 2.0 through tpm2-pkcs11; on FreeRTOS, at least one secure element's PKCS#11 library, and in QEMU a software token (Q-2). | Partial | SoftHSM2, tpm2-pkcs11 (`check.sh tpm`) and the QEMU software token; a secure element waits for hardware |
| ID-12 | M | R | When it opens the identity, the client checks that its TLS Certificate message, the IDevID and the CA certificates stored with it, fits the TLS send buffer, and refuses by name a chain that doesn't, rather than failing every handshake. The limit is documented for integrators (architecture, R-13). | Done | `test_identity.c` |

### 4.6 Cloud services

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| CLOUD-1 | M | B | Work with any MQTT server that supports MQTT 5, or MQTT 3.1.1 with the 3.1.1 build (MQTT-2), over mutual TLS: within the limits each server's CONNACK sets on its connection, and only that connection (docs/cloud-interop.md). Tests use Mosquitto and EMQX. | Done | `test_profile.c`; each CONNACK limit, and a limit that ends with its connection: `test_session.c`, `test_modules.c`; the modules against them: `test_fwd.c`, `test_cfg_simple.c`, `test_recon.c`; the system tests marked `emqx` against EMQX and Mosquitto, for both MQTT versions (`scripts/check.sh emqx`, CI's `emqx` job; api-design.md, section 27) |
| CLOUD-2 | M | B | Provide a profile for AWS IoT Core: endpoint, ALPN, client ID rules, and its limits on topic length, topic levels, keep-alive and message size. The profile documents an IoT policy that ties the client ID and the device's topics (REG-2) to `${iot:Certificate.Subject.SerialNumber}` (client-plan.md, section 2). | Done | `test_modules.c`, `test_profile.c` |
| CLOUD-3 | S | P | Provide a profile for Azure IoT Hub with X.509 authentication: the user name format and its topic rules. | Postponed | IoT Hub's MQTT v5 connection profile generally available (cloud-interop.md, question 9) |
| CLOUD-4 | S | P | Cloud-specific services, such as AWS Device Shadow, can be added as separate modules on top of the public API, without changing the core. | Done | `test_modules.c` |
| CLOUD-5 | M | R | Work with AWS IoT Core's just-in-time registration (JITR). For the client, this means presenting a certificate chain that JITR can verify against the registered CA (ID-6). AWS closes the first connection while it registers the certificate, so the client must reconnect, which CONN-3 already covers. | Postponed | AWS IoT Core, milestone 3 |
| CLOUD-6 | M | R | The integrator's guide states what the cloud side must do for the client's model to be safe: authorize by the identity in the certificate, never by the client ID or a payload; tie the client ID to that identity; acknowledge a registration only after storing it, and handle a resent one idempotently; and monitor for unknown or misbehaving devices and shut them out automatically, because any device with a valid IDevID can connect and register (CLOUD-7); and keep each configuration domain within the size the device reports (CFG-9). | Done | [cloud-guide.md](cloud-guide.md); `test_security.py` |
| CLOUD-7 | M | R | Every device is limited at the broker until the cloud releases it: it may publish its registration and its configuration model's reports, and receive their answers and maintenance, and nothing else; releasing it (answering `stored`) widens that to its whole namespace, and holding it narrows it again. The integrator's guide says so, with the policies for AWS IoT Core and Mosquitto; says to deauthorize at the first component that meets the identity rather than revoke, and to end the connection when the authorization changes where the broker doesn't apply it to a connection already up; and says that the device's gate is no access control (cloud-interop.md, question 11, option D; api-design.md, section 32). | Done | [cloud-guide.md](cloud-guide.md), sections 2 and 5; `test_authorization.py`, on Mosquitto and EMQX |
| CLOUD-8 | M | R | A server whose Maximum Packet Size is below the registration or a reconciliation message is said once a connection, at error level, with the message's size and the server's limit (`server_too_small`). Registration sends nothing more on that connection and its gate stays shut; a reconciliation message is lost, as QoS 0 allows, and tried at the resend time. Because the limit is the server's word, and a server may be in an attacker's hands for a while: no message is cut down or left without a section to fit; nothing about the limit is kept past its connection or counts toward a fallback (RCN-22); any value MQTT 5 allows is taken safely; and the logs it causes are bounded by connections, not by tries (cloud-interop.md, question 7). | Done | `test_reg.c`, `test_recon.c`, `test_hostile_server.py` |

### 4.7 Application interface

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| API-1 | M | P | The public API is a small set of C functions: initialise, connect, publish, subscribe, unsubscribe, disconnect, and a step function that the platform loop calls. | Done | `include/iotc/iotc.h` |
| API-2 | M | P | Other tasks call the API through a fixed-size queue that wakes the event loop (EVT-1, PAL-3). | Done | `test_session.c` |
| API-3 | M | P | Every function returns a status code. The client never calls `abort()`, `exit()` or `assert()` in release builds. | Done | `test_connect.c`, `test_status.c` |
| API-4 | M | P | The client tells the application when each QoS 1 publish is acknowledged, or that it failed. | Done | `test_session.c` |
| API-5 | M | P | The application owns all buffers it gives the client, and the API says how long the client may use each one. | Done | `test_messages.py` |

### 4.8 Event loop

The owner decided on a strict event-loop design, to keep the client safe
and predictable. These requirements make "strict" checkable. Strictness is
the goal, not a dogma: if measurements on the reference devices show that a
requirement here cannot be met in practice, for example because a step that
cannot be split is too long (EVT-4), the owner reconsiders that requirement
on the basis of the numbers.

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| EVT-1 | M | R | All of the client's work happens in one event loop, in one task or thread. No other task touches the client's state. | Done | The design (architecture); `iotc.h` says which calls other tasks may make |
| EVT-2 | M | R | Only the loop's wait blocks (`pal_wait()`). Every other call, in the core, the TLS transport and the PAL, returns at once, with "would block" if it cannot proceed. | Done | `iotc_pal.h`, `transport_tls.c`; the exceptions are EVT-4's |
| EVT-3 | M | R | Each step does a bounded amount of work, such as a set number of received packets and queued commands, and then returns, so that timers are never starved. | Done | `test_session.c` |
| EVT-4 | M | R | Calls that cannot be made non-blocking are listed, with their measured worst-case duration on each reference device. Today these are the token's signature (`C_Sign`), CPU-heavy cryptography in the TLS handshake (the server's certificate chain and ECDHE), and reading one TLS record (architecture, section 4.2). | Partial | The calls are listed (architecture); their timings wait for hardware |
| EVT-5 | M | P | Name resolution goes through the PAL without blocking: the PAL starts a lookup, and the loop polls for its result. On Linux, the main candidate is c-ares, driven by the loop, with the DNS servers set by the client's configuration where the device's environment allows it (architecture, D-13). | Done | `test_connection.py` |
| EVT-6 | M | P | Callbacks to the application run in the loop, must return quickly, and must not block. From a callback, the application may call the public API, which queues the command for the next step. | Done | `iotc.h`; the command queue (`test_session.c`) |
| EVT-7 | M | P | Given the same inputs (times, received bytes, API calls), the core always makes the same outputs and calls. Unit tests drive it with a fake clock and a fake PAL (TEST-1). | Done | `test_connect.c` |
| EVT-8 | S | P | The loop reports how long each step took, and the longest step so far, so the application can feed a watchdog and catch steps that run too long. | Done | `test_connect.c` (`longest_step_us`) |
| EVT-9 | M | P | No recursion, and the stack depth of each step is bounded and measured (MEM-5). | Done | `misc-no-recursion` in `.clang-tidy`; MEM-5 |

### 4.9 Logs and diagnostics

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| LOG-1 | M | P | The client reports events through the PAL's log function: event ID, severity and a few typed fields. Formatting is the PAL's job. | Done | `iotc_pal.h`, `test_log.c` |
| LOG-2 | M | P | The events form a versioned log contract, so tests can rely on them (tiny-test-harness LOG-3, LOG-4). | Done | `test_log.c`; `check_log_contract.py`; every event in the system, firmware and Linux device tests, against `log-events.toml` |
| LOG-3 | M | P | Log levels and text can be removed at build time to save space. | Done | `test_log.c`, `qemu_run.py` |
| LOG-4 | M | P | Logs never contain secrets: no PINs, keys or message payloads unless a debug build asks for them. | Done | `test_forwarder.py` (`test_the_logs_hold_no_secrets`) |
| LOG-5 | S | P | The client keeps counters, such as connections, failures by cause, messages sent and received, and the time spent connected, for the application to read or publish. | Done | `iotc_stats()`; `test_counters.c`, `test_connect.c`; the sums in `tests/unit/fixture.c`, after every test |

### 4.10 Registration, and the simple configuration model

**Decided by the owner on 2026-12-08,** from the plan in
[client-plan.md](client-plan.md), which explains the reasons.

**The module and the topics**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| REG-1 | M | R | Registration and configuration are optional modules on top of the public API (API-1): registration, and beside it a configuration model, the reconciled one or the simple one (api-design.md, section 25). The core doesn't depend on them, and a product with its own exchange leaves them out. Their code is measured as its own line beside MEM-2, with each model. | Done | `mapsize.py`, `size_recon.c`, `size_reg.c` |
| REG-2 | M | R | The device's topics are `d2c/{serial}/...`, which it publishes to, and `c2d/{serial}/...`, which it subscribes to, with no product prefix. `{serial}` is the IDevID's subject serialNumber, read from the certificate (ID-10), never set separately. An IDevID whose subject has more than one serialNumber is refused, as it doesn't say which names the device (decided by the owner on 2026-12-08). | Done | `make_tokens.py`, `test_security.py` |
| REG-3 | M | R | Topics, payloads and the receive buffer are checked against each other before use: a topic over the cloud profile's limits (MQTT-10), or a registration that doesn't fit its buffer, fails at start with a clear error, not at every connection. The default buffer holds the longest registration that the reference applications can write. | Done | `test_reg.c`, firmware `test_update.py` |

**Registration**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| REG-4 | M | R | On every connection, the module subscribes to the topic it reads, `c2d/{serial}/register/ack`, and the configuration model to its own: `c2d/{serial}/config/+` in the simple model. The module waits for its SUBACK and for the model to be ready, the simple model's SUBACK too, and only then publishes the registration to `d2c/{serial}/register` with QoS 0. It doesn't subscribe to `c2d/{serial}/#`, which would overlap the application's topics (architecture, D-19). | Done | `test_reg.c`; with the simple model `simple/test_registration.py` and `simple/test_simple_security.py`, with the reconciled one `test_reconciliation.py` and `test_security.py` |
| REG-5 | M | R | The module sends the registration again, with backoff, until the cloud acknowledges it on `c2d/{serial}/register/ack` (and, with REG-14, until the answer is `stored`). It uses one request ID for every resend on a connection: 32 random bits from the PAL's random source, new for each connection. | Done | `test_reg.c` |
| REG-6 | M | R | An acknowledgement `stored` makes the device registered, and opens the gate (REG-8). `refused` is reported to the application with its reason: the gate stays shut, the device stays connected and asks again (REG-14), and no refused delay follows. A message can't send a device away; only the broker or TLS can (CONN-9, CONN-10; api-design.md, 29.2). | Done | `test_reg.c`; `simple/test_registration.py`, `simple/test_simple_security.py` (registration is the same in both models) |
| REG-7 | M | R | The acknowledgement is the cloud's current word on the connection's registration: a later one for the same request replaces an earlier one, such as `hold` after `stored`, which shuts the gate again. One with another request ID, or the same word again, changes nothing, and is logged. | Done | `test_reg.c`, `simple/test_registration.py` |
| REG-8 | M | R | The device keeps its states apart. Until the registration is acknowledged on the current connection, only the module's own messages are sent: an application publish fails at once with a clear error. The module tells the application when the device becomes registered, and every new connection starts again as not registered. An application's QoS 1 message not yet acknowledged when the connection was lost waits too: it is sent again only once the new registration is answered `stored`, before anything new, and is reported as expired if its expiry runs out first. The cloud may have held the device in between, and its server would refuse the message, lose it, or close the connection for it (decided by the owner on 2026-12-29, in place of 2026-12-08's exception; architecture, R-16; api-design.md, section 53). One QoS 1 place is the modules' own, so messages that wait never keep a health report back. | Done | `test_modules.c`, `test_reg.c`, `test_health.c`; `test_authorization.py`, on Mosquitto and EMQX, and with a server that closes the connection; `simple/test_registration.py` and `test_reconciliation.py`, on every connection with each model |
| REG-13 | M | R | An acknowledgement `hold` holds the device: it stays connected, its gate shut (REG-8), and the application is told, to decide what stopping means for the product. Its configuration model goes on: it reports, takes changes and answers fetches, so that the cloud can put the device right and then release it with `stored` (cloud-interop.md, question 11, option A; api-design.md, section 29). | Done | `test_reg.c`, `test_recon.c`, `test_cfg_simple.c`; `simple/test_registration.py`, `test_reconciliation.py` |
| REG-14 | M | R | Until the answer is `stored`, the module sends the registration again with the same request ID, with backoff up to `IOTC_REG_RESEND_MAX_MS`, a build-time value: after silence, `hold` and `refused` alike. An answer doesn't restart the backoff. A lost message either way is then a delay, never a dead end (api-design.md, 29.4). | Done | `test_reg.c`, `simple/test_registration.py` |
| REG-15 | M | R | Until the registration is answered `stored` on the connection, and while held or refused, nothing received on the application's subscriptions or the forwarder's reaches them: each message is acknowledged as MQTT asks, logged, counted and dropped, as what a kept session's broker queued while the device was away arrives then. The registration's acknowledgement and the configuration models' messages pass. A subscription the application marks for maintenance passes once the connection is answered `hold`, never before an answer and never while refused, so a held device can still be updated or restarted. Without the registration module, nothing changes (cloud-interop.md, question 11, option B; api-design.md, section 31). | Done | The contract (`asyncapi.yaml`, the `maintenance` channel) and the cloud guide, sections 3, 6, 7 and 8. `test_reg.c`: dropped before `stored`, maintenance only while held, nothing while refused, a hold ended with its connection, everything without registration. `test_reconciliation.py`, on Mosquitto and EMQX: a command queued on a kept session dropped before `stored` and while held, answered after; maintenance passing a hold and not a refusal; with MQTT 5, an expired command never arriving. The tours and `simple/test_registration.py`: a command sent too early is dropped |

**The registration payload**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| REG-9 | M | R | The registration is a JSON object: its format version `v`, the request ID `req`, the `serial` (for the cloud to cross-check only), and sections. | Done | `test_reg.c` |
| REG-10 | M | R | Each section is a name and a function that writes one JSON object into the registration. The client writes `client` (MQTT version, TLS version and the largest packet it can receive) and `config` (CFG-4, or the reconciliation module's announcement, RCN-4); the PAL writes `platform` (such as model, firmware version, boot count and reason, as far as the platform knows them); the application can add its own. | Done | `test_modules.c`, `test_reg.c`, `test_tls.c` |
| REG-11 | M | R | Sections write through a small JSON writer that escapes strings and refuses to write past its buffer, without `snprintf` or stdio (Q-11). A section that doesn't fit fails the registration with a clear error, naming the section. | Done | `test_json_writer.c`, `test_reg.c` |
| REG-12 | M | R | Received JSON, acknowledgements and configuration domains alike, is read with coreJSON, in place, without allocation. | Done | `test_json_reader.c` |

**Simple configuration (teaching model)**

The simple model is kept for teaching, and isn't deployed: students of
IoT architecture can build it, run it (`iotc-ref-simple`) and compare it
with the reconciled model, the default (section 4.12;
[configuration-models.md](configuration-models.md)). Decided by the
owner on 2026-12-15 (api-design.md, section 25). Its own code is
`src/cfg_simple/`, a module beside registration, and its contract
`api/asyncapi-simple.yaml`; [config-simple.md](config-simple.md)
describes it.

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| CFG-1 | M | R | The cloud configures the device in domains. Each is a name, a version and a JSON object, sent on `c2d/{serial}/config/{domain}`. The device acknowledges each on `d2c/{serial}/config/{domain}/ack` with the version it applied, or a refusal and its reason. Both are QoS 0; the cloud sends again until it has the acknowledgement. | Done | `test_reg.c`, `test_registration.py` |
| CFG-2 | M | R | The client and the application register a handler for each domain they own. A handler checks the whole domain before applying any of it, and refuses it whole if any part is wrong. A domain no handler owns is refused as unknown, never ignored. | Done | `test_reg.c` |
| CFG-3 | M | R | A setting that can't change on a live connection, such as the keep-alive, is applied from the next connection, and its acknowledgement says so. | Done | `test_reg.c`, `test_registration.py` |
| CFG-4 | M | R | The registration's `config` section reports, for each domain, the version the device has, so the cloud sends only what differs. The module treats these values as opaque, so they can later become hashes (CFG-7) without changing it. | Done | `test_registration.py` |
| CFG-5 | M | R | A device that keeps no configuration across a restart (CFG-6) starts each boot with its capabilities off and its parameters at their built-in values (CFG-10), and reports version 0 for every domain. | Done | `test_reg.c`, `test_registration.py` |
| CFG-6 | S | R | Later, the device keeps its configuration across a restart, through a storage interface in the PAL, because resending every domain on every connection costs too much on many SIM data plans. A stored domain is checked like a received one before it is applied; a broken one is discarded, and the device falls back to version 0: its capabilities off, its parameters at their built-in values (CFG-10). | Done | Linux: `pal/linux/store.c`, `test_cfg_simple.c`, `test_pal_linux.c`, `test_registration.py`. FreeRTOS, in the reconciled model (RCN-14): LittleFS on the board's flash (`pal/common/iotc_store_lfs.c`), `test_store_lfs.c`, and in QEMU `tests/firmware/test_recon.py`, across restarts and a power cut at every flash operation (api-design.md, section 24). The Nucleo's flash driver waits for its board port |
| CFG-7 | C | R | For devices with many large configurations, the device reports a hash of each domain's content instead of a version, so the cloud can compare it with what it intends. Met by the reconciled model, built for this kind of shortcoming; the simple model keeps its opaque versions by design. | Done | The reconciled model's reports carry each domain's content hash (RCN-6): `test_recon.c`, `test_recon_device.c`, `test_reconciliation.py` |
| CFG-8 | M | R | The client owns two domains: `debug`, with the log level for each module at run time, within what the build kept (LOG-3), and `mqtt`, with the keep-alive and the reconnect backoff's limits. | Done | `test_modules.c`, `test_reg.c`, `test_registration.py` |
| CFG-9 | M | R | A domain must fit the device's receive buffer, or the device can't receive it (MQTT-8). The registration tells the cloud the limit (`client.max_packet`, REG-10), and the integrator's guide says the cloud must keep each domain within it (CLOUD-6). | Done | `test_registration.py` |
| CFG-10 | M | R | The cloud is authoritative for the configuration it gives. A domain that controls capabilities, what sends data or acts, such as the application's telemetry or the forwarder's rules, starts with them off, and version 0 means off: the cloud enables what it wants by sending the domain complete, and a setting it leaves out is off, not a default. The device keeps what it was given across reconnects, and across a restart where it keeps configuration (CFG-6). The client's own domains, `mqtt` and `debug`, are parameters, with no "off": they start at built-in values, which config-simple.md lists (CFG-8). Decided by the owner on 2026-12-12. The reconciled model's twin is RCN-21. | Done | `test_registration.py`, `test_simple_tour.py`, `test_simple_security.py` (api-design.md, section 22) |

### 4.11 Forwarding

**Decided on 2026-12-11: to be built** (Q-12), after the design, PoC-3
(section 6) and the comparison with Mosquitto's bridge (architecture,
section 11.10). The design is in [architecture.md](architecture.md),
section 11. Origin **R** marks what the owner decided on 2026-12-10 and
2026-12-11. The rest are proposals, settled when the implementation is
planned.

A forwarder passes messages between a broker on the device, which local
programs publish to, and the cloud, by rules that select topics and rewrite
their names. **Up** is local to cloud and **down** is cloud to local.

**The module**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| FWD-1 | M | R | Forwarding is an optional module for Linux only, on the module interface (architecture, D-18). It isn't meant for low-power devices: FreeRTOS builds leave it out, and it doesn't count towards MEM-1 or MEM-2. | Done | The `fwd` preset; `scripts/size.sh fwd` |
| FWD-2 | M | R | It forwards both ways: up and down rules. | Done | `test_fwd.c`, `test_forwarder.py` |
| FWD-3 | M | P | It uses the device's one cloud connection, which it shares with the application and the other modules: one identity (ID-2), one session, one client ID (ID-10). | Done | `test_fwd.c`, `test_forwarder.py` |
| FWD-4 | M | P | Its local connection is to a broker on the same host only, through a Unix socket or a loopback TCP address, without TLS. TLS-4 stays as it is for the cloud. Connecting to it doesn't block (EVT-2): the local leg is our own, on coreMQTT's codec (architecture, section 11.2). | Done | `test_fwd_linux.c`; `test_forwarder.py` (Unix socket and loopback TCP) |

**Rules**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| FWD-5 | M | R | A rule is a direction, a source filter, which may have wildcards, and a target topic template. The forwarder never changes a payload. | Done | `test_rules.c` |
| FWD-6 | M | P | A template is text with two kinds of placeholder: `{n}`, the n-th level of the source topic below its namespace (FWD-7), counted from 1; and `{#}`, the levels that the filter's `#` matched. Nothing more: no routing on the payload, and no scripts. | Done | `test_rules.c`, `fuzz_rules.c` |
| FWD-7 | M | P | Each direction has a fixed **namespace** on each side, set locally by the integrator (FWD-26): by default the local `cloud/out/` up and `cloud/in/` down, and the cloud's `d2c/{serial}/fwd/` up and `c2d/{serial}/fwd/` down (REG-2). A rule's source filter and target template are written below them, so no rule can read or write outside them. | Done | `test_rules.c`, `test_fwd_linux.c`, `test_forwarder.py` |
| FWD-8 | M | P | Rules are checked before use: filters and templates are well formed, a placeholder's level exists in every topic the filter can match, and the namespace with the template's fixed part fits the cloud profile's limits (MQTT-10). A target that is still invalid for a message, such as one that is too long, drops that message, counted, and stops nothing else. | Done | `test_rules.c`, `fuzz_rules.c` |
| FWD-9 | M | P | Within a direction, no two rules' filters can match the same topic. Overlapping rules are refused, so each message has one rule and is sent once. A message in a namespace that no rule matches is dropped and counted. | Done | `test_rules.c`, `fuzz_rules.c`, `test_forwarder.py` |
| FWD-10 | M | P | Forwarding can't loop: the local up and down namespaces must not overlap, which is checked at start, so nothing the forwarder writes locally is read back. | Done | `test_forwarder.py` |

**QoS, retained messages and properties**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| FWD-11 | M | R | A message keeps its publisher's QoS, but QoS 2 becomes 1: the forwarder subscribes with QoS 1 at most, and publishes at the QoS it received. | Done | `test_fwd.c`, `test_forwarder.py` |
| FWD-12 | M | P | The retain flag is forwarded only if a rule asks for it. Up, such a message waits for a connection whose server keeps retained messages, never sent without its flag; QoS 0, which can't wait, is dropped (cloud-interop.md, question 4). Subscriptions don't ask for retained messages again on a reconnect (MQTT 5's Retain Handling 1), so a reconnect doesn't forward old messages again. | Done | `test_fwd.c`, `test_local_leg.c`, `test_session.c`, `test_forwarder.py` |
| FWD-13 | S | P | With MQTT 5 on both sides, the content type, the payload format indicator and the message expiry (what is left of it) are passed on. Other properties, such as user properties, response topic and correlation data, are dropped. This needs properties in the client's publish API (architecture, section 11.7). | Done | `test_session.c`, `test_local_leg.c`, `test_fwd.c`, `test_forwarder.py` (api-design.md, section 20) |

**When one side is slower than the other**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| FWD-14 | M | R | Up, a QoS 1 message isn't lost because the cloud is slow, away or holds the device's messages, as long as the local broker can keep it. The forwarder holds a persistent session with the local broker: a fixed client ID, no clean start, and a long session expiry. It acknowledges a QoS 1 message to the local broker only when the cloud has acknowledged it, or refused it for good, and its CONNECT sets Receive Maximum to its window, so in a stall the broker holds the rest (PoC-3, findings 36 and 38). It stays connected and keeps reading through any stall, so QoS 0 can't crowd QoS 1 out of the broker's queue (PoC-3, finding 43). On every local connection where the broker has no session for it, it subscribes again. The local broker then queues the messages within the settings of FWD-34 (PoC-3, question 1). | Done | `test_forwarder.py` |
| FWD-15 | M | P | The forwarder holds a bounded number of up messages, its window, that it has read and the cloud hasn't acknowledged. None of them is acknowledged to the local broker, so a crash of the forwarder loses none: the broker sends them again, and the cloud may get up to a window of them twice (PoC-3, finding 36). The window sets the most QoS 1 messages it carries: about the window divided by the cloud's round trip (PoC-3, finding 12). So the window is configured from the rate the product must forward and the cloud's round trip, and the throughput it gives is reported. | Done | `test_forwarder.py` |
| FWD-16 | M | R | Up, QoS 0 messages may be dropped while the cloud stalls, and every drop the forwarder makes is counted for its rule. Nothing overtakes an older message on its own cloud topic: a QoS 0 message with an older QoS 1 message waiting on its topic is dropped, and a QoS 1 message waits behind it, so a topic's latest message and its retained message are its newest (cloud-interop.md, question 3). A QoS 0 message never takes the place of a QoS 1 message: not in the forwarder, not in the cloud's publish rate while QoS 1 messages wait, and not in the local broker, which drops QoS 0 first for a forwarder that keeps reading (PoC-3, finding 43) and queues none for one that is down (FWD-34). The forwarder drops QoS 0 while its window is full and for one round trip after (PoC-3, finding 13). QoS 0 messages have a small pool of buffers of their own, as the client keeps a message until it is sent (PoC-3, finding 31), and the forwarder reads a few small messages at a time, so the pool doesn't overflow in a steady stream (PoC-3, finding 39). | Done | `test_fwd.c`, `test_forwarder.py` |
| FWD-17 | M | P | Down, the forwarder never stops reading the cloud connection, which the application and the other modules share. It holds messages for the local broker in a bounded buffer. When the buffer is full, it drops QoS 0 messages first, then the oldest QoS 1 message, and counts each drop. | Done | `test_fwd.c` |
| FWD-18 | M | P | The forwarder stays within the cloud profile's publish rate for one connection (CLOUD-2), such as AWS IoT Core's. Reaching the limit counts as a stall. | Done | `test_fwd.c`, `test_modules.c` |
| FWD-19 | M | P | While the registration module holds the device's publishes (REG-8), or the cloud connection is down, up forwarding is stalled, not failed. | Done | `test_fwd.c`, `test_forwarder.py` |
| FWD-20 | M | P | A message larger than the cloud profile's limit, or the local broker's maximum packet, is dropped and counted, and up said once a connection at error level (`fwd.too_large`). A message within the profile's limit but larger than one connection's maximum packet (its CONNACK) waits for the next connection while later messages on other cloud topics pass it, counted and said once a connection (`fwd.over_server`): that limit is the server's word, and dropped and acknowledged locally, the message would be lost for good to a server set up wrong or in an attacker's hands (cloud-interop.md, question 2). It is never cut short. | Done | `test_fwd.c` |

**Remote configuration**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| FWD-25 | M | R | The cloud can configure the forwarder's rules remotely, as a configuration domain `fwd` (CFG-1), with its version reported in the registration (CFG-4) (decided by the owner on 2026-12-11). In the reconciled model it is a reconciled domain `fwd`, its rules in CBOR (`api/schemas/recon/domains/fwd.schema.json`), read with the same checks as the JSON ones (decided by the owner on 2026-12-15). Since step 15 the forwarder works only in the reconciled model (api-design.md, section 25.7). | Done | `test_forwarder.py`, against the PoC's cloud; `test_fwd.c`; `test_rules.c`, every rule set through both readers |
| FWD-26 | M | P | Remotely set: the rules, with their options (retain, FWD-12). Set only locally, by the integrator: the local broker's address, credentials and session, the namespaces (FWD-7), the memory the forwarder may use (slots, the down buffer, the largest message), and the limits on the cloud connection (FWD-18, the most rules). The cloud can't point the forwarder at another broker, move its namespaces, or make it use more memory. | Done | `fwd.schema.json`, `fwd-local.schema.json`, `test_fwd_linux.c` |
| FWD-27 | M | P | The local namespaces are the boundary of what may leave and enter the device: a local program opts in by publishing under the up namespace, and remote rules can't reach any other local topic. The local broker's access control lets the forwarder's user read only the up namespace and write only the down one, and the integrator's guide sets it so. Existing programs with fixed topic names are moved into the namespace by the broker's own remapping, not by the forwarder. | Done | `test_rules.c`; the broker's access control (forwarder guide, section 4) |
| FWD-28 | M | P | A received `fwd` domain is checked whole before any of it is applied (CFG-2): every check of FWD-6 to FWD-9 and the most rules (FWD-26). A refusal names the rule and the reason. | Done | `test_rules.c`, `test_forwarder.py` |
| FWD-29 | M | P | A change of rules never changes a subscription: the forwarder has one local subscription, to the up namespace, and one cloud subscription, to the down namespace, both made at start. A new rule set replaces the old one in one step, between two messages, so no message is lost to the change. Messages already in the forwarder keep the target their old rule gave them. | Done | `test_fwd.c` |
| FWD-30 | M | P | Each rule has a name that the configuration gives it, and its counters (FWD-21) follow the name across changes, so a changed rule keeps its history and a new one starts at zero. The diagnostics say which `fwd` version is in use: in the reconciled model, the content's hash in hex, as the cloud has it. | Done | `test_reg.c`, `test_forwarder.py` |
| FWD-31 | M | P | With the registration module, the forwarder forwards nothing until the cloud's `fwd` domain arrives, or a kept one is restored (CFG-6, CFG-10): its rules are a capability. In the reconciled model, a new device's `fwd` is the empty map: no rules. The local configuration file gives rules only to a product without the module, which has no cloud configuration; with the module, rules in the file are refused at start. Forwarding makes CFG-6 more valuable: without it, nothing is forwarded after a restart until the cloud's rules arrive again. Changed by the owner on 2026-12-12 (api-design.md, section 22). | Done | `test_forwarder.py`: nothing forwarded before the cloud's rules, local rules refused with registration, and with `--state-dir` on Linux the cloud's rules apply after a restart (CFG-6) |
| FWD-32 | M | P | The `fwd` domain must fit the device's receive buffer (CFG-9). As the forwarder runs only on Linux, its builds can have a larger buffer than the constrained devices' default, and in the reconciled model a larger domain, 16 KiB (`RECON_DOMAIN_BYTES`). | Done | `config/iotc_fwd_config.h`; forwarder guide, section 6 |
| FWD-33 | M | P | The local configuration is a JSON file. Its `fwd` member has the same format as the remote domain, and both are read with the same code (REG-12) and checked by the same JSON Schema in `api/` (D-17). Secrets, such as the local broker's password, are in a separate file that the configuration names. | Done | `test_fwd_linux.c` |
| FWD-34 | M | P | The integrator's guide sets the local broker for the forwarder, as PoC-3 measured them for Mosquitto: persistence on; an autosave policy chosen for the product, between losing the queue in a broker crash and writing to flash on every change; queue limits (`max_queued_messages`, `max_queued_bytes`) for the longest stall the product must survive; and QoS 0 not queued for disconnected clients (`queue_qos0_messages false`). | Done | `test_forwarder.py` |
| FWD-35 | M | P | The forwarder's build sets the client's QoS 1 slots (`IOTC_QOS1_SLOTS`) to at least the forwarder's window, as the client's default of 4 would limit it (PoC-3, finding 12). The server's Receive Maximum limits it too, and the forwarder reports when that is the smaller. The forwarder refuses to start with a window larger than the client's QoS 1 slots: past them, the extra messages could only wait in the forwarder, and on libmosquitto they were lost (PoC-3, finding 30). | Done | `config/iotc_fwd_config.h`, `test_fwd.c`, `test_forwarder.py` |
| FWD-36 | M | R | The forwarder's messages count for the device's publish limit (MQTT-12): over it, they wait as at the profile's rate (FWD-18). Because no default fits a device that forwards for others, the forwarder refuses to start until the integrator has set both of the limit's rates; none at all is a choice too (agreed with the owner on 2026-12-29). | Done | `test_fwd.c`, `test_forwarder.py` |

**Diagnostics and tests**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| FWD-21 | M | R | The forwarder reports what it does, through log events (LOG-1) and counters the application can read or publish (LOG-5). For each rule: messages forwarded, and drops by reason (QoS 0 in a stall, a full down buffer, no rule, an invalid target, too large, refused by the server). For each stall that lasts longer than a configured time, by default 100 ms, as shorter ones are frequent and mean nothing (PoC-3, finding 14): its start, end, length and cause: the cause that began it, the one it ended under, and each cause's time within it (cloud-interop.md, question 5). The time with the window full, the buffers' peaks, and the time from local receipt to the cloud's acknowledgement. What the local broker says about its own losses, as a hint, not a count: a lost session when the forwarder reconnects. Brokers' drop counters aren't standard, so the forwarder doesn't read them. | Done | `test_fwd.c`, `test_forwarder.py` |
| FWD-22 | M | P | Every rule, its counters and its stalls can be read at run time, so a support person can see why a message didn't arrive. | Done | `iotc_fwd_stats()`, `test_fwd.c` |
| FWD-23 | M | P | System tests run the forwarder against a real Mosquitto as the local broker and the harness's broker as the cloud. They cover the template forms, the QoS policy, a cloud that stalls (through the harness's proxy) with QoS 1 surviving it and QoS 0 drops counted, a restart of the forwarder, and rules that overlap or loop being refused. | Done | `test_forwarder.py` |
| FWD-24 | M | R | Design first. Before anything is built, the design is reviewed, PoC-3 shows it is feasible and chooses how to build it (section 6), and an honest comparison with the alternatives (Q-12), against the same criteria, shows what building it adds (decided by the owner on 2026-12-10 and 2026-12-11). | Done | PoC-3; architecture, section 11; Q-12 |

### 4.12 Configuration (the reconciled model)

**Decided by the owner on 2026-12-14,** after the design in
[config-reconciliation.md](config-reconciliation.md), its PoC and the C
spike (the PoC's README). The design explains the reasons, and its
section numbers are given as "design, 2.x". The default configuration
model since 2026-12-15 (api-design.md, section 25), in the client's
build, the reference application and firmware, and the tour. The simple
model (section 4.10) is kept apart, for teaching: a device uses one or
the other, and nothing migrates between them (decided by the owner on
2026-12-14).

Each domain's state is its schema version, its content's hash, and two
counts: `n`, the last change from the cloud it applied, and `e`, the
local edits since. The device reports that state; the cloud compares it
with what it wants, and sends a change that expects the state it saw.

**The module and the topics**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| RCN-1 | M | R | Reconciliation is an optional module on the module interface, beside the registration module, and apart from the simple model (CFG-1 to CFG-10): its own code, headers and library, `iotc_recon`. The core doesn't depend on it. Its code is measured on its own line. | Done | `iotc_recon` in `CMakeLists.txt`; `scripts/size.sh tls12+recon`; `poc/config-reconciliation/c/size.sh` |
| RCN-2 | M | R | Its topics are `d2c/{serial}/cfg/<type>` and `c2d/{serial}/cfg/<type>` (REG-2), the message's type being the topic's last part: `state`, `audit` and `content` up, `state/ack`, `audit/ack`, `change` and `fetch` down. It subscribes to `c2d/{serial}/cfg/#` only. Every message is at QoS 0: acknowledgements, and the reports that answer changes, do QoS 1's work (design, 2.3). | Done | `api/asyncapi-recon.yaml`, `api/schemas/recon/`; `test_recon.c`, `test_reconciliation.py`, which checks every message against its schema |
| RCN-3 | M | R | Every payload is deterministic CBOR (RFC 8949, section 4.2.1), of a subset: integers, byte and text strings, arrays, maps, false, true and null, nested at most `RECON_MAX_DEPTH` deep. Each starts with `v`, the protocol's version. What arrives is checked whole before anything in it is read, without recursion (EVT-9), and a message that fails is ignored. | Done | `test_c_cbor.py` (against Python's checker), `test_recon.c`, `test_recon_cbor.c`, `fuzz_recon.c` |
| RCN-4 | M | R | With the registration module (REG-1), the module sends nothing until the registration is answered `stored` or `hold` on the connection (REG-8, REG-13) and its subscription is granted. The registration's `config` section is then the module's announcement: the model, `recon`, the build's limits (RCN-17), and `state`, a digest of every domain's schema and content hash, for the cloud to compare with what it intends (api-design.md, 29.3). It gives registration that section through `iotc_recon_model()`. | Done | `test_recon.c`, `test_json_vectors.c`, `test_reconciliation.py`, `register.schema.json` |
| RCN-5 | M | P | Topics and limits are checked against each other at start, as REG-3: the topics within the cloud profile's limits, the largest message the device sends within the client's send queue, and the largest change within its receive buffer. A build that can't work fails at start with a clear error. | Done | `test_recon.c`: a build within its limits, and the profile's limits; `test_recon_limits.c`: the module built with domains larger than the receive buffer takes fails at start; `recon_config.h` refuses at compile time a domain larger than the send queue takes |

**State and changes**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| RCN-6 | M | R | Each domain's state is its schema version, its content's hash (the first 128 bits of SHA-256), `n` and `e` (design, 2.1). A domain without configuration is the empty map, which is valid in every schema (design, 2.4). | Done | `test_recon.c`, the PoC |
| RCN-7 | M | R | The device reports every domain at each connection (a full report), and after a change only the domains it changed. It sends a report again, with what the domains have then, until the cloud acknowledges it. Reports are numbered by a block taken from storage once a start, and a count in RAM, so a restart never reuses a number (design, 2.3). The numbers are a life's: a device that starts without its counters takes a new random life, sent in every report and audit message and echoed in their acknowledgements, so the cloud starts the numbers again after the storage was lost (decided by the owner on 2026-12-15). | Done | `test_recon.c`, `test_reconciliation.py`, the PoC's `test_acks.py` |
| RCN-8 | M | R | A change names the state it expects, `n` and `e`, and its schema. The device applies it only if its domain is in that state and schema, and the application finds the content valid. Otherwise it answers with its state. A content the application refuses is answered with a report that names the change as rejected (design, 2.5). | Done | `test_recon.c`, `test_reconciliation.py` |
| RCN-9 | M | R | A rebase adopts the device's own content: a change with the content's hash in place of its bytes, applied only if the hash is the device's (design, 2.6). | Done | The PoC's `test_rebase.py`, on the C device |
| RCN-10 | M | R | A fetch is answered with the domain's content, or with its state if the content is no longer that hash. | Done | `test_recon.c`, `test_reconciliation.py`, the PoC's `test_acks.py` |
| RCN-11 | M | P | A message is answered in the step that read it. The device marks what it owes while the client reads; the module's step sends it. What the client's queue can't take stays owed and is tried again. | Done | `test_recon.c`; the PoC with `RECON_FLUSH=random` |

**The application's domains and storage**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| RCN-12 | M | R | The application gives each of its domains a name, the firmware's schema version, a check of a content's validity, the function that applies a content, a conversion from older schemas, and the content a new device starts with. At start, each domain's stored content, or the initial one, is applied before the first step. | Done | `test_recon.c`, `test_reconciliation.py` |
| RCN-13 | M | R | After a firmware update to a newer schema, the device converts the content and reports the schema it converted from. A content it can't convert starts again from the empty map. A stored domain the firmware no longer has is kept, and refuses changes (design, 2.7). | Done | `test_recon.c`, the PoC |
| RCN-14 | M | R | The device keeps its domains, its report block and its audit events across a restart, as records in the PAL's storage, each replaced whole. An event is written before the domain it records, and a start voids an event whose domain was never written. With power failing at any write, the next start finds the invariants holding. A domain whose record is lost starts again from its initial content at `n = 0`, and storage lost whole is a new life (RCN-7): either way the cloud, which keeps the factory's base, configures it again (design, 2.1). Each record carries a CRC-32, checked at the start with the content's hash: a record with a bit flipped is damaged, and treated as lost; an audit event damaged, or of a domain damaged, is counted as lost; the start logs how many records were damaged (design, 2.5). Storage that refuses the start's writes doesn't stop the device: it runs with what storage has, reports nothing and takes no change, and tries again until storage takes them (decided by the owner on 2026-12-23). | Done | `test_recon_device.c` and `test_recon.c`, with bits flipped in each kind of record, and each write of a start refused; `fuzz_recon.c`, with storage damaged and flipped; Linux: `pal/linux/store.c`, `test_pal_linux.c`, `test_reconciliation.py`, with a damaged record and wiped storage; the PoC's `test_c_storage.py`. FreeRTOS: `test_store_lfs.c`, with a power cut at every program and erase of a simulated STM32C5 flash, and `tests/firmware/test_recon.py` in QEMU, where after a cut at each flash operation the device and the PoC's cloud reconcile again (api-design.md, section 24) |
| RCN-20 | M | R | Every device has the client's own domains, `debug` and `mqtt`, before the application's and counted in `RECON_MAX_DOMAINS`: the simple model's settings and limits (CFG-8), as CBOR maps (`api/schemas/recon/domains/`). Each is the whole of its settings; the empty map is the built-in ones. `debug` sets the log levels at once and `mqtt` the keep-alive and reconnect delays from the next connection. Both are kept as every domain is. The application's domains may not take their names. | Done | `test_recon.c`, `test_reconciliation.py` |
| RCN-21 | M | R | The cloud is authoritative for the configuration it gives, as in the simple model (CFG-10). A domain that controls capabilities, what sends data or acts, such as the application's telemetry or the forwarder's rules, starts with the empty content, which means off: the cloud enables what it wants by sending the content complete, and a setting it leaves out is off, not a default. The device keeps what it was given across reconnects and restarts (RCN-14). The client's own `debug` and `mqtt` are parameters, with no "off": what their content leaves out is the client's built-in value (RCN-20). Decided by the owner on 2026-12-15 (api-design.md, section 25.4, decision 3). | Done | `test_reconciliation.py`, `test_tour.py`, `test_forwarder.py`, `tests/firmware/test_recon.py`, `tests/firmware/test_ref.py` |
| RCN-22 | M | R | New `mqtt` content from the cloud is on trial until a connection with it has its registration answered, `stored` or `hold`; the trial survives a restart. After `IOTC_MQTT_FALLBACK_TRIES` (3) attempts with it that got through the TLS handshake but whose CONNECT wasn't accepted, CONNACK refusals included, spread over at least `IOTC_MQTT_FALLBACK_SPAN_MS` (30 minutes), the device takes the change back, to the state before it; from content that had passed, to the initial content at `n` 0, and logs it at error level with what led to it. Each report of the domain names the change as `rejected` until the next is applied. Network and TLS failures never count, nor does a connection accepted and lost after, as only the CONNECT carries the domain's keep-alive; the device's own content, at `n` 0 or with local edits, is never taken back. Because a server can cause every ending that counts, a server in an attacker's hands for a while can't take a change back unless it refuses the device for the whole span, which it could do anyway; and no setting that chooses the broker or what the device trusts (an endpoint, a trust anchor, credentials) may be taken back on endings a server can cause (api-design.md, sections 30 and 33; issue #8). | Done | `test_recon_device.c` (the trial, both levels, storage refused and damaged) and `test_recon.c` (the failures counted, accepted connections not counted, the span, the log); the PoC's `test_fallback.py`, with device.py and the C device; `test_reconciliation.py`, on both builds: CONNECTs refused for their keep-alive, three quick refusals not enough, on Mosquitto and EMQX, and Mosquitto's own `max_keepalive`, which refuses an MQTT 3.1.1 CONNECT and answers MQTT 5's with its Server Keep Alive |

**Local edits**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| RCN-15 | M | R | A local edit is taken only with a licence that the integrator's verifier accepts for this device, this domain and the time. Without a verifier, every local edit is refused. A build may leave local edits out entirely (design, 2.8, 2.11). | Done | `test_recon.c`, `test_recon_device.c`, `test_recon_cbor.c` and `fuzz_licence.c` (the example verifier), the PoC's `test_limits.py` and `test_c_psa.py` |
| RCN-16 | M | R | Each local edit is an audit event: the domain, the counts, the contents' hashes before and after, the time, the licence's ID (UTF-8 text: the device refuses an edit whose ID isn't, or is longer than it keeps) and the tool's reason code, passed through and never read. The device sends the events until the cloud acknowledges them, and counts those its queue had to drop. The queue's length is the integrator's, 0 for none (design, 2.3, 2.11). | Done | `test_recon.c`, `test_recon_device.c`, `fuzz_recon.c`, the PoC's `test_limits.py` |

**The integrator's choices and the record**

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| RCN-17 | M | R | The limits are build-time settings: the most domains, the largest content, local edits or not, the audit queue's length, and the largest message. The device announces them (RCN-4), and the cloud checks a change against them before it sends it (design, 2.11). | Done | `recon_config.h`, `test_reconciliation.py`, the PoC's `test_limits.py` |
| RCN-18 | M | P | The module reports what it does through log events (LOG-1): its start, its state, each message received and sent, each content applied or refused and why, local edits, and messages it ignores. Contents and licences are never logged. | Done | `test_recon.c`, `test_log.c`; log-events.md, module `recon` |
| RCN-19 | M | P | The module is tested against the PoC's cloud over a real broker: the reference application's telemetry domain, reconciled (`iotc-ref --register`). | Done | `test_reconciliation.py` |

### 4.13 The health report

What a device tells the cloud about itself, for operations. Decided by the
owner on 2026-12-27; [health-report.md](health-report.md) has the design and
the reasons. The contract comes first, the module after it.

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| HLT-1 | S | R | The report is a JSON message on `d2c/{serial}/health`, with a schema. Each field and value has a fixed number as well, for a later CBOR form, and a number is never used again for another. | Done | `api/schemas/health.schema.json`, `api/asyncapi.yaml`; `api/check_api.py` |
| HLT-2 | S | R | An optional module sends the report, attached like registration. A product without it pays nothing. | Done | `iotc_health.h`, `src/health/`; `test_health.c`, `scripts/size.sh tls12+health` |
| HLT-3 | S | R | The client writes its own part: attempts, failures and connections ended by reason, the time connected, messages sent, given up, received and dropped, the round trip of a ping, the longest wait for a PUBACK, and the longest step. Counters run from the start, peaks from the last acknowledged report. | Done | `iotc_stats()`, `iotc_peaks_take()`; `test_counters.c`. The module that sends them is HLT-2 |
| HLT-4 | S | R | The application gives its work expected and done, and its problems now. A report without the work shows that the application doesn't give it. A problem that ended before a report told of it is told once, with the time since its end. | Done | `iotc_health_work()`, `iotc_health_problem()`; `test_health.c`, `test_health_threads.c` |
| HLT-5 | S | R | The report goes at QoS 1, every hour by default, which the cloud can change; right after another message, or in place of the ping nearest to its time, up to half a keep-alive early or late; at once when a problem begins or ends, but not within 5 minutes of the last, and that wait doubles with each such report in a row; and after a restart, once the registration is answered `stored` or `hold`. It never goes before the device's own data. | Done | `test_health.c`; the domain: `iotc_health_recon.h`, `test_recon.c`; `tests/system/test_health.py`, and on FreeRTOS `tests/firmware/test_health.py` |
| HLT-6 | S | R | The connection is a part of its own, the same for each kind, and a modem another, in every device that has one: technology, strength and quality, registrations and PDP contexts lost with their causes, data used, and the moment of the last loss. Reading them never blocks the loop (EVT-2). | Done | `iotc_health_modem.h`, `src/health/modem.c`, `pal_segments()`; `test_health_modem.c`, `test_ref_modem.c` and `test_health.py`, with a simulated modem; no real one yet |
| HLT-7 | S | P | A report is at most 1,200 bytes, so that it fits in one packet on a mobile network too. A part that doesn't fit is left out whole, but for the modem's, which gives up its last groups first. | Done | `IOTC_HEALTH_PAYLOAD_MAX`; `test_health.c`, whose every report is checked against the schema (`check_health_reports.py`) |
| HLT-8 | S | R | A limited device may send its report: the cloud guide's limited policy allows that topic, and no other beside those it had (CLOUD-7). | Done | cloud-guide.md, section 2; `test_authorization.py` |
| HLT-9 | S | P | The report tells nothing about people or places, and has no secrets: no cell, no address, no number of the SIM or the modem. | Done | The schema has none; `additionalProperties` refuses them in the parts it describes; `test_health_modem.c` looks for the cell in every report. A product's own sections and problem codes are its own to check |

### 4.14 Messages that the device obeys

Whatever tells the device to do something may come twice, late or without
end, from a cloud that is faulty or in an attacker's hands. The device
protects itself. [command-guide.md](command-guide.md) has the reasons, and
the rules for a product's own commands, which the client doesn't read.

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| CMD-1 | M | P | For each message that a device obeys, the documents say who reads it, what happens when the same one or an old one comes, how often it is obeyed, and whether it writes to storage. No message is added without that. | Done | command-guide.md, section 2 |
| CMD-2 | M | P | The reference applications do each command that changes something once, by its ID, which every command must have. A repeated one gets the first one's reply, and the same ID with another content is refused. A retained command is never done. | Done | `test_ref_commands.c`, `test_commands.py`, `fuzz_ref.c` |
| CMD-3 | M | P | The reference applications limit how often they obey a command, and an order to restart or to update, each kind by itself. The limits for orders hold across a restart. What brings the device to its safe state is always obeyed. The replies leave the telemetry room among the messages that wait for their acknowledgement, on a slow link too. In a flood, the first refusal is answered if the device may answer, the log gets at most a line a second, and it is a problem in the health report. | Done | `test_ref_limit.c`, `test_ref_commands.c`, `test_ref_maint.c`; `test_commands.py`, `test_restart.py` and `test_health.py` (system), `test_restart.py` (firmware) |
| CMD-4 | M | P | The client limits how often it applies and stores a change of the configuration, and answers a fetch, without keeping out for long a change that puts the device right. Each domain has a limit of its own. A change that switches a domain off is always taken. One too many is dropped before anything is written, so the cloud sends it again; an answer too many waits, and isn't lost. The log and the health report say so. | Done | `test_recon_device.c`, `test_recon.c`; `test_reconciliation.py` and `test_health.py` (system), `test_recon.py` (firmware), `fuzz_recon.c`; api-design.md, section 62 |

## 5. Quality requirements

The numbers below are starting points. The first measurements on the
reference devices (section 7) will replace them.

| ID | Pri | Origin | Requirement | Status | Evidence |
|---|---|---|---|---|---|
| MEM-1 | M | B | On a Cortex-M4 with TLS 1.2, ECDSA P-256 and MQTT 5, the client uses at most 52 KiB of RAM in total, including Mbed TLS, with a 16 KiB TLS receive buffer. With smaller TLS records (TLS-9), at most 32 KiB. The first budget, 48 KiB, was set before the flash store, which takes 3.4 KB, and was raised by the owner on 2026-12-24. | Done | `test_memory.py`, also with a real cloud's certificate sizes, and `memory_report.py`, which fails over the budget (`scripts/memory.sh firmware`, before each release). With small records the client uses at most 31.9 KiB, and 35.9 KiB counting all of the pool as built, on 2026-12-24 |
| MEM-2 | M | B | Code size on a Cortex-M4 (`-Os`): at most 32 KiB for the core, coreMQTT and PAL, and at most 96 KiB for everything including Mbed TLS. Decided after the spike: measured in MEM-1's configuration (TLS 1.2, ECDSA P-256, MQTT 5), with TLS 1.3 reported beside it, and without the C library (Q-11). The first budget, 24 KiB, was raised to 32 KiB by the owner on 2026-12-22 (R-11): both budgets are checked by every change, with the FreeRTOS PAL's measured code, 2,232 B, counted until a device's PAL can be measured. | Done | `scripts/size.sh tls12`, check.sh's step `size`: the core, coreMQTT and PAL 31,127 B, 1,641 B within; everything 92,837 B, 5,467 B within (2027-01-01) |
| MEM-3 | M | R | The core and coreMQTT allocate no memory dynamically. Mbed TLS takes its memory from a fixed pool set at build time, sized from its measured peak and the pool's own overhead (architecture, R-15). | Done | Sizes set in `iotc_config.h`; the Mbed TLS pool (R-15) |
| MEM-4 | M | P | Memory use does not grow over time: after 10,000 reconnects or 1,000,000 messages, the peak is the same as after the first. | Done | `memory_report.py`, `test_memory.py` |
| MEM-5 | M | P | Stack depth is measured on the RTOS build, and the client's task stack size is documented. | Done | At most 2,824 B of the reference firmware's 6,144 B (2027-01-01, `scripts/memory.sh firmware`; api-design.md, section 12) |
| MEM-6 | M | P | The network stack's RAM is budgeted apart from MEM-1, because the integrator configures it and other code shares it, but it is never left out. The client documents what it needs from the stack (sockets, TCP window, MTU, select or poll). The RTOS build measures the smallest stack configuration that passes the system tests, and every report of MEM-1 gives "client plus network stack" beside it. | Done | `memory_report.py`, `test_memory.py` |
| PERF-1 | S | P | The time from starting to connect to CONNACK is measured on each reference device, split into DNS, TCP, TLS and MQTT. | Postponed | Waits for hardware |
| SEC-1 | M | P | Code that reads data from the network is covered by fuzz tests. coreMQTT and Mbed TLS are already fuzzed. | Done | `fuzz_local_leg.c`, `fuzz_rules.c`, `fuzz_recon.c`, `fuzz_licence.c`, `fuzz_reg.c`; the CONNACK, `fuzz_connack.c`; messages too large for the device, `fuzz_drop.c`; the reference applications' own parsers, `fuzz_ref.c`; the health report's interval and what a modem says, `fuzz_health.c` |
| SEC-2 | M | P | Random numbers for TLS come from a hardware source or the OS, never from a fixed seed. | Done | `iotc_pal_linux.c`; on FreeRTOS the board's source, `test_entropy.c` in test builds only |
| SEC-3 | M | P | A security policy (`SECURITY.md`) says how to report vulnerabilities, and the project follows the security releases of coreMQTT and Mbed TLS. | Done | `SECURITY.md` |
| CODE-1 | M | P | C99. Builds without warnings with GCC and Clang at `-Wall -Wextra -Werror`, and passes cppcheck and clang-tidy. | Done | The `gcc`, `clang`, `cppcheck` and `tidy` steps of `check.sh` |
| CODE-2 | S | P | Follow MISRA C:2012 where it is practical, with documented deviations. | Done | The `cppcheck` step runs `scripts/misra/check.py`; what is left out, and why: `scripts/misra/exceptions.txt`. Guided by the rules, not a claim of compliance (api-design.md, section 51) |
| CODE-3 | M | P | Builds with CMake. Each dependency's version is pinned. | Done | `scripts/fetch.sh`, `CMakeLists.txt` |
| TEST-1 | M | P | The core is unit tested on the host with no hardware and no network. | Done | `tests/unit/` with the fake PAL (`check.sh unit`); each file's coverage against its floor (`check.sh coverage`, `scripts/coverage_floors.txt`) |
| TEST-2 | M | P | System tests run with tiny-test-harness against the Linux build, and against the FreeRTOS build in QEMU, in CI. | Done | `.github/workflows/check.yml` |
| TEST-3 | S | P | The same system tests run on the hardware reference devices. | Postponed | Waits for hardware |

**Memory budget** (decided after the spike, 2026-12-08). The
spike's own client, with the default Mbed TLS configuration decided in
architecture D-15, measured on QEMU's Cortex-M3 (RAM, TLS 1.3, 16 KiB
receive and 2 KiB send buffers) and for a Cortex-M4 at `-Os` (code). Each
budget leaves room for what the spike doesn't have: the public API, the
command queue, subscriptions, QoS 1 slots and profiles.

| RAM (MEM-1, then 48 KiB, 49,152; 52 KiB since 2026-12-24) | Spike | Budget |
|---|---|---|
| The client's state, static (`client_t`: queues and buffers set at build time) | 5,400 | 6 KiB |
| Mbed TLS's static data | 624 | 1 KiB |
| Mbed TLS's pool: heap peak 30,049, plus the pool's overhead (R-15) | 30,049 | 35 KiB |
| The client task's stack, used, with logging (MEM-5) | 2,828 | 4 KiB |
| **The client** | **38,901** | **46 KiB**, 2 KiB unassigned |
| Beside it: the network stack, FreeRTOS-Plus-TCP for one connection (MEM-6) | 11,917 | the integrator's |

During a reconnect the network stack can hold the old socket and the new
one, about 6.3 KiB more with the reference configuration (architecture,
R-19). The integrator's heap allows for it.

With smaller TLS records (TLS-9) the receive buffer shrinks from 16 KiB to
4 KiB. Measured on 2026-12-24 with the largest certificates, the client
uses 31.9 KiB ([memory.md](memory.md), section 3).

| Code (MEM-2) | Spike | Budget |
|---|---|---|
| Core, coreMQTT 5.0.2 and backoffAlgorithm | 19,864 | |
| PAL, from the spike's FreeRTOS socket layer and platform code (Cortex-M3) | about 1,900 | |
| **Core, coreMQTT and PAL** | **about 21,800** | **24 KiB**: 2.8 KB left |
| Mbed TLS, TLS 1.2 only | 63,248 | |
| **Everything, TLS 1.2** (MEM-2's configuration) | **about 85,300** | **96 KiB**: 13 KB left |
| Everything, TLS 1.3 too (reported beside it) | about 97,100 | 1.2 KB left |
| Not counted: the C library (newlib-nano) | 14,264 | Q-11 |

## 6. How to check the assumption first

Two proofs of concept and a spike come before the client itself. Their
answers decide the main design choices in
[architecture.md](architecture.md), section 8. The proofs of concept are
independent and can run in parallel.

### PoC-1: PKCS#11 signing in Mbed TLS (decided)

**Status, 2026-12-07:** done. The opaque driver works on Mbed TLS 3.6.8,
4.1.2 (the 4.x LTS) and 4.3.0, on Linux and as FreeRTOS firmware in QEMU (Cortex-M3): with Mbed TLS
3.6 and corePKCS11, and with Mbed TLS 4 and a stub token on PSA, since
corePKCS11 supports only Mbed TLS 2.x and 3.x. R-9 is answered. corePKCS11
differs from a standard PKCS#11 token in several ways and leaks three
mutexes per `C_Initialize`. Results: [poc/pkcs11-signing](../poc/pkcs11-signing/README.md).

Mbed TLS has no PKCS#11 support of its own, and Mbed TLS 4.0 removed the
old ways to plug in an external key. This is the project's biggest
technical risk (R-1), so it gets a dedicated proof of concept.

It is done when it shows, with numbers:
1. A TLS 1.2 and a TLS 1.3 handshake whose signature is made by an ECDSA
   P-256 key in SoftHSM2, through PKCS#11, on Linux. The key is
   non-extractable, which tiny-test-harness checks (harness TLS-8).
2. The same on Mbed TLS 3.6 LTS and on 4.0, or a clear reason why one of
   them is not practical.
3. The same on FreeRTOS in QEMU with corePKCS11. corePKCS11 itself uses
   Mbed TLS for its cryptography, so a signature goes from Mbed TLS, through
   PKCS#11, back into Mbed TLS. The PoC must show that this works without
   re-entering Mbed TLS's PSA core in a way it doesn't allow (R-9).
4. The code size and RAM the bridge adds, and how long `C_Sign` takes
   (EVT-4).

If PKCS#11 turns out badly, or has a limitation on FreeRTOS that we can't
work around, the fallback is the platform's PSA key store, such as TF-M
(architecture, section 6.2, option C).

### PoC-2: coreMQTT in a strict event loop (decided)

**Status, 2026-12-07:** done, for MQTT 5 with coreMQTT 5.0.2 and for MQTT
3.1.1 with coreMQTT 2.3.1. Option A works on both with the public API only:
the loop sends CONNECT and reads CONNACK, then `MQTT_Connect()` runs on the
CONNACK already received and does its own session handling. Nothing waits,
MQTT-6 works, and the step adds 460 bytes on a Cortex-M4 (360 for 3.1.1).
Changed on 2026-12-25 for MQTT 5, which no longer runs `MQTT_Connect()`
(architecture, D-14).
coreMQTT 5.x supports only MQTT 5 and still waits for CONNACK. It is 13.4 KB
against 2.3.1's 5.0 KB, and has two bugs that the client works round.
Results: [poc/mqtt-event-loop](../poc/mqtt-event-loop/README.md).

`MQTT_Connect()` waits for CONNACK in a loop, which the event loop cannot
allow (EVT-2). The decided way round it is to send CONNECT and read CONNACK
with coreMQTT's serializer functions (architecture, D-14). But
`MQTT_Connect()` does more than wait: it marks the connection as open in
coreMQTT's state, resets or keeps the record of unacknowledged messages
depending on `session present`, and resends them. If we bypass it, we may
have to do that work ourselves (R-2).

It is done when it shows, against Mosquitto through tiny-test-harness:
1. Which way works, with the coreMQTT version we choose:
   - **A.** Serializer functions for CONNECT and CONNACK, then coreMQTT's
     normal API (`MQTT_Publish()`, `MQTT_ProcessLoop()`) for the rest. This
     needs a supported way to put its state into "connected".
   - **B.** Only the serializer functions, with our own state for packet
     IDs, unacknowledged QoS 1 messages and keep-alive.
   - **C.** A coreMQTT version that already connects without waiting.
2. That nothing else in the chosen way waits, such as `MQTT_ProcessLoop()`
   when only part of a packet has arrived.
3. That a QoS 1 message unacknowledged before a dropped connection is
   resent with DUP after a reconnect to a persistent session, and that the
   client subscribes again when the session is gone (MQTT-6). The harness's
   proxy mode withholds the PUBACK and drops the connection (harness
   MQTT-6).
4. Whether coreMQTT 5.x still supports MQTT 3.1.1.
5. How much code the chosen way adds, compared with using `MQTT_Connect()`.

If none of A to C is clean, the options are a small change to coreMQTT,
offered upstream, or reconsidering EVT-2 for the CONNACK wait, on the
basis of the numbers (section 4.8).

### Spike: the whole path

**Status, 2026-12-07:** questions 1 and 2 answered; 3 and 4 wait for
milestone 3, against AWS IoT Core, which the owner postponed. Nothing
blocks apart from the listed steps; the longest is the server's chain check,
and restartable ECC doesn't remove it (architecture, D-16). With a trimmed
Mbed TLS (architecture, D-15) the client meets MEM-1 (38.9 KB) and MEM-2
(about 85.3 KB with the PAL; with TLS 1.3, about 97.1 KB, beside it)
(section 5, memory budget). Results:
[poc/spike](../poc/spike/README.md).

Once PoC-1 and PoC-2 work: coreMQTT, backoffAlgorithm and Mbed TLS joined by the
smallest possible code, on Linux, in the event-loop design (section 4.8).
It connects to Mosquitto through tiny-test-harness, and to an AWS IoT Core
test account with JITR. It answers:

1. Does the whole path stay free of blocking calls, apart from the steps
   that cannot be split (EVT-4)?
2. How much RAM and code do the pieces actually use?
3. Does AWS IoT Core honour smaller TLS records (R-3)?
4. Does an IDevID-profile certificate register through JITR, and which
   certificates must the client send for it (ID-6)?

Projects worth comparing at the same time, so we don't rebuild something
that exists:

| Project | Why compare |
|---|---|
| FreeRTOS reference integrations (such as `iot-reference-stm32u5`) | Already joins coreMQTT, corePKCS11 and Mbed TLS on FreeRTOS, but tied to one board and to FreeRTOS. |
| AWS IoT Device SDK for Embedded C | The same libraries with Linux demos. It isn't a single portable client. |
| Eclipse Paho Embedded C | A small MQTT client with its own transport hooks. |
| wolfMQTT with wolfSSL | A complete alternative stack with PKCS#11 support. It needs a commercial licence for closed products. |

### PoC-3: forwarding (done)

**Status, 2026-12-11: done.** All five questions are answered
([poc/forwarding](../poc/forwarding/README.md)):
- feasible within the local broker's limits and settings;
- reconnects to the local broker cost about 1 ms and no messages;
- the local leg: libmosquitto's external loop and our own client on
  coreMQTT's codec, each measured in a prototype with the real client;
  the owner chose our own (architecture, section 11.2);
- Mosquitto's bridge keeps QoS 1 through stalls as well as the
  forwarder does;
- the bridge can use a PKCS#11 key through OpenSSL 3's pkcs11-provider,
  with caveats.

Q-12 is answered: build the module (architecture, section 11.10).

**Proposed on 2026-12-10, made a proof of concept on 2026-12-11.** The
forwarding module (section 4.11) has high potential value, but whether it
works as designed depends on how a real local broker behaves in a stall.
PoC-3 decides that before anything is built (FWD-24). It runs on Linux,
against a real Mosquitto as the local broker, the harness's broker as the
cloud, and the harness's proxy to stall the cloud. It runs the same
scenarios against Mosquitto's own bridge, so that the comparison in Q-12
rests on measurements rather than on documentation.

It answers:

1. **Feasibility.** Does Mosquitto keep QoS 1 messages for the
   forwarder's persistent session through a stall, both while the
   forwarder doesn't read and after it disconnects, within
   `max_inflight_messages`, `max_queued_messages` and `max_queued_bytes`,
   and across a broker restart with persistence? Do QoS 0 messages take
   room that QoS 1 messages need (FWD-14, FWD-16)? Can the forwarder see
   the broker's drops for its session?
2. **The stall modes.** Does the local connection stay up while the
   forwarder doesn't read, and with what keep-alive? Which threshold
   between not reading and disconnecting works, and how often does a
   stall near it make the forwarder reconnect (architecture,
   section 11.11)?
3. **The local leg.** libmosquitto's external loop, a second `iotc_t`,
   or our own client on coreMQTT's codec (architecture, section 11.2): code, RAM, how each fits the client's
   loop, and the work each needs.
4. **The comparison.** Under the same stalls, what do Mosquitto's bridge
   and the forwarder each lose, send twice or reorder, and how quickly do
   they catch up?
5. **The bridge's identity.** Can Mosquitto's bridge use the IDevID's key
   in a PKCS#11 token, as the client does (ID-1)?

**It decides:** whether the module is feasible as designed; the local leg;
the stall modes and their defaults; and, with the comparison in
architecture section 11.10, the answer to Q-12. Like PoC-1 and PoC-2, it
lives in `poc/` and stays out of the client's build.

## 7. Reference devices

Agreed by the owner (Q-5). Work started with the first and third, which
tiny-test-harness can run today. The hardware rows were revised on
2026-12-09 and are proposed until the owner orders them; architecture.md,
section 10.3, has the test bench that runs them. With PKCS#11, the key
store below each device stays behind the same interface.

| Device | OS | Key store | Why |
|---|---|---|---|
| x86-64 PC or container | Linux | SoftHSM2 | Development and CI. tiny-test-harness already provides SoftHSM2 tokens. |
| Raspberry Pi 5 (1 GB) with a TPM 2.0 module (such as Infineon OPTIGA SLB 9672) | Linux (aarch64) | TPM 2.0 through tpm2-pkcs11 | A real embedded Linux device with a hardware key store. TCG defines how a TPM holds an IDevID. It also hosts the test bench's GitHub Actions runner. |
| QEMU `mps2-an386` (Cortex-M4) | FreeRTOS + FreeRTOS-Plus-TCP | A PKCS#11 software token on PSA (Q-2) | FreeRTOS in CI without hardware. Its serial output goes to stdout, so the harness can run it as a DUT process. The Cortex-M4 replaced the planned `mps2-an385` (Cortex-M3) in step 7; MEM-1 and MEM-2 are stated for it. |
| NUCLEO-C5A3ZG (STM32C5A3, Cortex-M33 at 144 MHz) | FreeRTOS + FreeRTOS-Plus-TCP | The same PKCS#11 software token on PSA | FreeRTOS on real hardware, with wired Ethernet, so the network stack and PAL are the ones QEMU tests. Its on-board ST-LINK lets the bench flash it, reset it and read its serial log. |

Later candidates, for a hardware key store on a microcontroller (R-5):

| Device | OS | Key store | Why |
|---|---|---|---|
| STM32U5 board (B-U585I-IOT02A) | FreeRTOS + lwIP or FreeRTOS-Plus-TCP | TF-M or the STSAFE-A110 secure element | Cortex-M33 with TrustZone. It is the board of AWS's FreeRTOS reference integration, so there is working code to compare with. Its Wi-Fi module needs a network path of its own first. |
| ESP32 module with a built-in ATECC608 (such as ESP32-WROOM-32SE) | ESP-IDF (FreeRTOS) + lwIP | ATECC608, pre-provisioned with a certificate | Cheap and common. Its FreeRTOS and Mbed TLS are Espressif's own versions, which tests our portability. |

## 8. Using tiny-test-harness

The client is a good DUT for the harness, and a fair test of how useful the
harness is. What the harness already offers:

- **Client and proxy MQTT modes** (harness MQTT-7, MQTT-3, MQTT-6): check
  what the client publishes, and every packet it sends, including CONNECT,
  keep-alive and DUP flags.
- **Fault injection** (harness MQTT-6): withhold a PUBACK or PINGRESP, refuse
  a CONNECT, or drop the connection, to test CONN-2, CONN-3 and MQTT-6.
- **TLS recording** (harness TLS-4, TLS-7): check the versions, cipher
  suites, SNI and ALPN the client offers (TLS-2 to TLS-6, CONN-7), and the
  certificate it presents (ID-6).
- **Bad server certificates** (harness TLS-3): wrong host, untrusted CA,
  expired (TLS-4, TLS-8).
- **PKCS#11 tokens** (harness TLS-8): SoftHSM2 tokens per test, and a check
  that the key cannot be extracted (ID-3).
- **DUT processes and log contracts** (harness LOG-1, LOG-3): run the Linux
  build, or QEMU, and check its log events (LOG-2).

We develop the harness too, so gaps found here are fixed there:

- **IDevID test certificates** (ID-7): done in the harness (harness
  TLS-9, 0.4.0). Its
  `CertificateAuthority` issues IDevIDs from a manufacturer's root and
  intermediate CA, with the serial number, HardwareModuleName, no expiry
  and the key types 802.1AR allows, and the records show the identity.
  It also sets up a token as a factory would, with the key generated in it
  and the certificates written next to it (harness TLS-10).
- **TPM tokens** (R-5): a tpm2-pkcs11 token on a software TPM, for the
  Raspberry Pi's key store without the Pi. Done: first in the client's own
  tests, then moved into the harness as `TpmToken` (0.7.0), which the
  system tests use with `IOTC_TOKEN=tpm`.
- **Serial logs and hardware control for the real boards** (harness LOG-1,
  DEV-4 to DEV-6): built in the harness, and the firmware tests use them
  with QEMU (`boards/mps2-an386/dut.toml`). The Nucleo has its own `[dut]`
  file, `boards/nucleo-c5a3zg/dut.toml`, and is a process there too, run by
  `serial_run.py` ([architecture.md](architecture.md), section 10.3).
- **Measuring the DUT's memory use** stays outside the harness. It comes
  from the build and the target (MEM-1 to MEM-6).

## 9. Open questions

The working assumptions apply until we have answers.

| ID | Question | Why it matters | Working assumption |
|---|---|---|---|
| Q-1 | Who issues the IDevIDs, and how are they registered with the cloud service? | AWS IoT Core needs either the manufacturer's CA registered in the account (just-in-time provisioning) or each certificate registered on its own. This decides CLOUD-5 and the test setup. | **Answered:** AWS IoT Core is one target, with JITR (CLOUD-5). For the client, JITR means connecting with a certificate that JITR can verify. In tests, a test CA of our own imitates the manufacturer's. |
| Q-2 | Which key stores must the first version support on FreeRTOS? | A real secure element brings its own PKCS#11 library. corePKCS11 keeps the key in flash, which is weaker. | In QEMU, a small PKCS#11 software token of our own on PSA, grown from PoC-1's stub (1.4 KB). corePKCS11 is not an option: it works only with Mbed TLS 2.x and 3.x (PoC-1), and the client uses 4.1 (D-4). On hardware, one secure element. If PKCS#11 has a limitation on FreeRTOS we can't work around, the platform's PSA key store, such as TF-M. |
| Q-3 | Does the device use its IDevID for every connection, or only to obtain an LDevID? | 802.1AR expects an LDevID for everyday use, and an IDevID that never changes lets anyone who sees it track the device. AWS fleet provisioning, EST (RFC 7030) and BRSKI (RFC 8995) follow the LDevID pattern. | **Answered:** the IDevID directly. An LDevID is considered only when a concrete use case or requirement justifies a second identity (ID-8). |
| Q-4 | On Linux, is the deliverable a library that applications link, or a daemon that other programs send data to? | A daemon needs local IPC, configuration files and service integration. | **Answered:** a modular solution. A library is the default whenever it can be justified. Anything more, such as a daemon, needs its own justification. |
| Q-5 | Which hardware reference devices? | Determines the PALs, key stores and measurements. | **Answered:** section 7. Start with the devices tiny-test-harness can run: a PC with SoftHSM2, and QEMU. The hardware devices were revised on 2026-12-09: a Raspberry Pi 5 with a TPM and a NUCLEO-C5A3ZG. |
| Q-6 | lwIP or FreeRTOS-Plus-TCP first? | Each needs its own socket PAL. | FreeRTOS-Plus-TCP for QEMU, lwIP for hardware. Both, eventually. The spike ran on FreeRTOS-Plus-TCP in QEMU, with three differences from POSIX for the PAL to hide (architecture, section 7). |
| Q-7 | Is MQTT 5.0 needed in the first version? | It adds code and RAM. AWS IoT Core supports it. coreMQTT 5.x supports only MQTT 5, so 3.1.1 and 5 mean two coreMQTT versions (PoC-2). | **Answered:** MQTT 5 is the default, and 3.1.1 a build option (MQTT-1, MQTT-2). Popular brokers support MQTT 5, coreMQTT's new releases are MQTT 5 only, and its reason codes help. It costs 8.4 KB more code than 3.1.1 (PoC-2), which presses on MEM-2. |
| Q-8 | How does an RTOS device know the time before checking certificate dates? | Without it, TLS-4 cannot check expiry. | The firmware's build time as the earliest time, then SNTP. |
| Q-9 | Must a PKCS#11 PIN be supported, and where is it stored? | A TPM or SoftHSM2 needs a PIN. Many secure elements don't. | The PIN comes from the PAL's configuration and is never logged. |
| Q-10 | Licence? | Must suit coreMQTT (MIT) and Mbed TLS (Apache-2.0). | Apache-2.0, as in tiny-test-harness. |
| Q-11 | Does MEM-2's "everything" count the C library? | newlib-nano adds 14.3 KB to the spike's client, mostly `snprintf` and stdio, string functions, `gmtime_r` and `malloc` (spike, finding 9). It depends on the platform, and other code on the device shares it. Counted, the client with TLS 1.2 would be about 99.6 KB, over 96 KiB. | **Answered:** not counted, and reported beside MEM-2. The client avoids `snprintf` and stdio in its own code, so it doesn't pull them in. |
| Q-12 | Should we build the forwarding module (section 4.11), or should integrators use an existing bridge: Mosquitto's bridge, another edge broker's (such as NanoMQ's), or AWS IoT Greengrass? | A bridge that already does the job costs us nothing to maintain. Building one pays off only if it does clearly better on what matters: one cloud identity in PKCS#11 on one connection, registration's gate (REG-8), the cloud profile's limits, QoS 1 kept through a stall, diagnostics, size, and maintenance. | **Answered on 2026-12-11: build the module.** PoC-3 showed it feasible, and that the bridge is no better at delivery. The owner's reasons: a single connection to the cloud matters to many integrators, the effort is reasonable, and it keeps dependencies and the attack surface to a minimum: the cloud's TLS stays the client's Mbed TLS, with the key in the token. The local leg, chosen the same day: our own on coreMQTT's codec, with no new library, so OpenSSL isn't in the process at all (architecture, section 11.2). |
