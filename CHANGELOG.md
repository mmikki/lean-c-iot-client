# Changelog

All notable changes are listed here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). Before 1.0, a
minor release may change the public API. Every such change is listed under
"Breaking". [docs/maintaining.md](docs/maintaining.md), section 1, defines
the public API.

## [Unreleased]

## [0.1.0] - 2026-12-12

The first release: the client, its registration and forwarding modules,
on Linux and on FreeRTOS in QEMU. It is tested on emulated hardware only;
the hardware reference devices come next.

### Added

- **The client** (`include/iotc/iotc.h`): MQTT 5 on coreMQTT 5.0.2, or
  MQTT 3.1.1 on coreMQTT 2.3.1 (`IOTC_MQTT_V311`), over TLS 1.2 and 1.3
  on Mbed TLS 4.1.2. One non-blocking step function in the application's
  own loop, no dynamic allocation, and every buffer sized at build time
  (`include/iotc/iotc_config.h`). Connecting, keep-alive, reconnecting
  with backoff, sessions, QoS 0 and 1, subscriptions, and MQTT 5's content
  type, payload format and message expiry.
- **Device identity:** the IEEE 802.1AR IDevID's key behind PKCS#11, used
  through a PSA driver: SoftHSM2 in tests, a TPM 2.0 through tpm2-pkcs11
  on Linux, and a software token on FreeRTOS.
- **Platform layers** for Linux, with an HTTP CONNECT proxy and an
  asynchronous resolver, and for FreeRTOS with FreeRTOS-Plus-TCP.
- **Cloud profiles:** generic, and AWS IoT Core.
- **The registration and configuration module** (`iotc_reg.h`): the
  device registers, and sends nothing else until the cloud has stored the
  registration. It takes its configuration from the cloud by domain,
  kept across reconnects, and across a restart on Linux (FreeRTOS's
  storage waits for the hardware). The cloud is authoritative (CFG-10):
  capabilities, such as telemetry and the forwarder's rules, are off
  until the cloud enables them with a complete domain; the client's own
  settings start at built-in values. The interface is
  [api/asyncapi.yaml](api/asyncapi.yaml); its cloud side is in
  [docs/cloud-guide.md](docs/cloud-guide.md).
- **The forwarding module** (`iotc_fwd.h`, Linux and MQTT 5 only): a
  local broker's topics to the cloud and back, by rules from the cloud
  (or from a local file, without the registration module), with a
  window, a down buffer, rate limits and MQTT 5 properties carried both
  ways. [docs/forwarder-guide.md](docs/forwarder-guide.md) is for the
  integrator.
- **Logs:** JSON lines on Linux, a compact numbered form for a UART
  (`scripts/log_decode.py`); [docs/log-events.md](docs/log-events.md) is
  the contract.
- **Reference application and firmware:** `iotc-ref` on Linux, and
  firmware for QEMU's mps2-an386 (Cortex-M4).
- **The tour** ([docs/quick-start.md](docs/quick-start.md),
  `scripts/tour.sh`): one command runs a device through registration,
  the cloud enabling its telemetry, a new interval and a command, and
  shows the timeline and a sequence diagram.
- **Checks** (`scripts/check.sh`, in CI): gcc and clang builds, unit
  tests with a coverage floor per file, fuzzing, cppcheck and clang-tidy,
  and system tests with tiny-test-harness 0.10.0 on Linux, with a
  software TPM, and on the firmware in QEMU.

### Known limits

- **Memory** on QEMU's Cortex-M4 (MEM-1, 48 KiB): the client needs at
  most 40,233 B, and 47,573 B with Mbed TLS's pool as built (38 KiB).
  The network stack is apart: 13,220 B, or 19,652 B while a reconnect
  holds two sockets (architecture, R-19).
- **Code** on a Cortex-M4 at `-Os` (MEM-2): 90,299 B for the whole
  client with TLS 1.2, within 96 KiB; 101,970 B with TLS 1.3 too. The
  core and coreMQTT are 28,643 B, over their 24 KiB (R-11, accepted).
- **PSA's buffer copies are off** (`MBEDTLS_PSA_ASSUME_EXCLUSIVE_BUFFERS`;
  architecture, R-18): with them, a full 16 KiB TLS record doesn't fit
  the pool. A build where PSA calls cross a trust boundary, such as with
  TF-M, must turn them back on and size its pool for two more records.
- **Not yet tested on hardware** (TEST-3), nor against a cloud service:
  AWS IoT Core with JITR (CLOUD-5) is postponed.
- The receive buffer holds a full 16 KiB TLS record: asking the server
  for smaller records (TLS-9) is postponed.

[Unreleased]: https://github.com/mmikki/lean-c-iot-client/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/mmikki/lean-c-iot-client/releases/tag/v0.1.0
