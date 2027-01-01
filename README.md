# lean-c-iot-client

A small MQTT client in C for IoT devices: MQTT over TLS with an IEEE
802.1AR device identity behind PKCS#11, on Linux and FreeRTOS, in a strict
event loop with no dynamic allocation.

**Status:** 0.12.0 ([CHANGELOG.md](CHANGELOG.md)): the client, its
registration, configuration, health report and forwarding modules, on
Linux and on FreeRTOS in QEMU. Configuration reconciliation is the configuration
model, with the first one kept for teaching, and FreeRTOS keeps it on
flash. The registration is the cloud's checkpoint: a held device takes
only configuration, and maintenance if its application asks, and the
cloud guide keeps every device limited at the broker until the cloud
releases it ([docs/cloud-guide.md](docs/cloud-guide.md)). The reference
applications show how a device is restarted and updated from afar, with
signed images and a way back
([docs/maintenance-guide.md](docs/maintenance-guide.md)). Tested against
Mosquitto and EMQX, against a hostile server, and on emulated hardware
only; the hardware reference devices and AWS IoT Core come next. Before 1.0 a minor release may change the API
([docs/maintaining.md](docs/maintaining.md)).

New here? [docs/quick-start.md](docs/quick-start.md): one command runs a
device through registration, the cloud enabling its telemetry, a new
interval and a command, and shows each step.

**Configuration** comes in two models, each a module beside registration:
the reconciled model, the default, in which the device and the cloud
agree on each domain's content by its hash, with local edits and their
audit; and the simple model, kept for teaching, in which the cloud sends
each domain whole with a version. [docs/configuration-models.md](docs/configuration-models.md)
sets them side by side; `iotc-ref` and `iotc-ref-simple` run them.

## Related projects

The client is the centre of a small set of projects. To see them work
together, start with [lean-iot-cloud-demo](https://github.com/mmikki/lean-iot-cloud-demo):
`./demo.sh up` runs a cloud and its devices on one computer.

| Project | What it is |
|---|---|
| [lean-iot-cloud-demo](https://github.com/mmikki/lean-iot-cloud-demo) | A small cloud for this client's devices, with a web page to operate them. For demonstration only |
| [lean-iot-gateway](https://github.com/mmikki/lean-iot-gateway) | A reference server in place of a broker: an MQTT gateway in Rust, with PostgreSQL behind it. Early, and not for production |
| [tls-handshake-lab](https://github.com/mmikki/tls-handshake-lab) | Learn TLS by running real handshakes and seeing inside them |
| [tiny-test-harness](https://github.com/mmikki/tiny-test-harness) | The tests' harness: it plays a device's network peers and records everything in one timeline |

## Documents

| Document | What it holds |
|---|---|
| [docs/quick-start.md](docs/quick-start.md) | The tour: run a device against a broker, and read what happened |
| [docs/requirements.md](docs/requirements.md) | What the client must do, and the owner's decisions |
| [docs/architecture.md](docs/architecture.md) | How it is built: the event loop, TLS, identity, the platform layer, decisions and risks |
| [docs/api-design.md](docs/api-design.md) | The public API, the modules, and how they are tested |
| [docs/client-plan.md](docs/client-plan.md) | Why authorization, registration and the first configuration model work as they do |
| [docs/config-reconciliation.md](docs/config-reconciliation.md) | The configuration model, the default: local edits the cloud reconciles, by each domain's state |
| [docs/config-simple.md](docs/config-simple.md) | The simple configuration model, kept for teaching |
| [docs/configuration-models.md](docs/configuration-models.md) | The two models side by side, for students: the same tasks, what each costs |
| [docs/memory.md](docs/memory.md) | Where the client's RAM and flash go, and what could make them smaller |
| [docs/test-strategy.md](docs/test-strategy.md) | How it is tested: five levels, each defined by what it proves, from the build to the hardware bench, and how a product can be tested the same way |
| [docs/log-events.md](docs/log-events.md) | The log events: the contract the system tests read. [docs/log-events.toml](docs/log-events.toml) is the same for programs: the tests check every event against it |
| [docs/forwarder-guide.md](docs/forwarder-guide.md) | The forwarder, for the integrator: build, local file, local broker, sizing, diagnostics |
| [docs/relay-guide.md](docs/relay-guide.md) | For the integrator: a site whose devices reach the cloud through one Linux device, by a relay in a WireGuard tunnel. The files are in [app/site/](app/site/), and tested |
| [docs/site-connectivity.md](docs/site-connectivity.md) | A proposal: FreeRTOS devices that reach the cloud through one Linux device. Two designs compared, a relay and a tunnel |
| [docs/site-gateway.md](docs/site-gateway.md) | A draft for integrators: the architecture of a site gateway, with buffering, approved devices, signed commands and a hot spare. A first part is built, in lean-iot-cloud-demo |
| [docs/site-contract.md](docs/site-contract.md) | A draft for whoever builds a site gateway or its cloud: what the two send each other. Readings in batches, thrifty or live, the list of approved devices, the site's state. With a wind power plant as the example. lean-iot-cloud-demo runs all of it but the store |
| [docs/cloud-guide.md](docs/cloud-guide.md) | The cloud's side, for its builders: authorization, the registration handler, configuration, monitoring, holding and shutting devices out |
| [docs/health-report.md](docs/health-report.md) | What a device tells of its own condition, with its modem: the design, its cost and the reasons |
| [docs/command-guide.md](docs/command-guide.md) | For the integrator: what a device obeys, and how it protects itself from commands that come twice or without end |
| [docs/maintenance-guide.md](docs/maintenance-guide.md) | For the integrator: how to update and restart a device so that it can't be locked out |
| [docs/cloud-interop.md](docs/cloud-interop.md) | What the client does with what a server tells it, how Mosquitto and EMQX differ, and the questions it raised |
| [api/asyncapi.yaml](api/asyncapi.yaml) | The device–cloud interface every device shares; the configuration's in [asyncapi-recon.yaml](api/asyncapi-recon.yaml) and [asyncapi-simple.yaml](api/asyncapi-simple.yaml); a site gateway's, a draft, in [asyncapi-site.yaml](api/asyncapi-site.yaml); the schemas in [api/schemas/](api/schemas/) |
| [docs/upstream-issues.md](docs/upstream-issues.md) | Problems found in the libraries the client uses |
| [docs/maintaining.md](docs/maintaining.md) | What the version number covers, how a release is made, and how a change reaches main |
| [CONTRIBUTING.md](CONTRIBUTING.md) | Running the checks, and what a pull request needs |
| [poc/](poc/) | The proofs of concept and the spike that settled the design |

## Building and checking

Everything runs in a container, so the only requirement is
[Podman](https://podman.io/docs/installation).

```sh
scripts/check.sh changed            # what your change can affect the most, while you work
scripts/check.sh                    # every default check, as CI runs them
scripts/check.sh unit               # only the unit tests
scripts/podman.sh cmake --preset gcc && scripts/podman.sh cmake --build --preset gcc
```

GitHub Actions runs `scripts/check.sh` in the same container on every push
to main and every pull request ([.github/workflows/check.yml](.github/workflows/check.yml)).
Its default steps are split over jobs that run at the same time:
`check` (the contract, GCC's builds, unit tests, coverage, size, cppcheck
and the TLS pool), `clang` (its builds, fuzzing and clang-tidy), `system`
(`system` and `tpm`), `device` (`firmware`) and `linux`; `emqx` and
`sanitizers` run beside them, and `arm64` (`gcc`, `unit` and `system`) and
`arm64-tpm` (`tpm`) on a 64-bit Arm machine. Each job keeps its
step logs as the run's `<job>-logs` artifact.

`changed` picks the steps from the files that differ from `origin/main`
(`scripts/changed.sh`), and names those it leaves to CI, which runs them
all. On a machine with at least eight processor threads, steps run at the
same time, in groups; on a smaller one, one after another, as in CI.
`IOTC_TOGETHER=0` or `1` chooses. If tests fail only when steps run
together, look at the processor's speed first: a laptop that saves power
can be several times slower under a long load.

`scripts/check.sh` fetches the pinned libraries (`scripts/fetch.sh`), then
runs:

| Step | What |
|---|---|
| `api` | `api/check_api.py`: the schemas, their examples, references, and the AsyncAPI documents against AsyncAPI's JSON Schema |
| `asyncapi` | AsyncAPI's own CLI validates the four AsyncAPI documents |
| `gcc`, `clang` | Builds with both compilers, warnings as errors; and the release build, with the default Mbed TLS configuration (preset `release`) |
| `unit` | The unit tests, with Unity and a fake platform layer; the store on LittleFS again under the address and undefined behaviour sanitizers |
| `lto` | The unit tests again, but for the storage, on the client optimised at link time (`IOTC_LTO`), and what that saves on a Cortex-M4 (`scripts/size.sh lto`) |
| `coverage` | The unit tests again with gcc's coverage; each file's lines and branches against its floor in `scripts/coverage_floors.txt` |
| `levels` | The core compiles at every build-time log level |
| `decoder` | `scripts/log_decode.py` decodes `tests/log/compact.txt` as expected; and the log contract agrees with its numbers and its document (`scripts/check_log_contract.py`) |
| `size` | The code size on a Cortex-M4 at `-Os` (`scripts/size.sh tls12`) against MEM-2's budgets: 32 KiB for the core, coreMQTT and PAL, 96 KiB for all of the client |
| `fuzz` | libFuzzer, with the sanitizers, on what reads data from the network, storage or a tool (`tests/fuzz`): the registration and the simple model, reconciliation and its licences, the server's CONNACK, messages too large for the device, the health report's interval and what a modem says, the forwarder's local leg and rules, and the reference applications' orders, updates, records and a site's domains |
| `poc` | The tests of the configuration reconciliation's proof of concept (`poc/config-reconciliation`), with its device in Python and in C |
| `cppcheck`, `tidy` | Static analysis; `cppcheck` also checks the rules of MISRA C:2012 that suit this code (`scripts/misra/`) |
| `system` | The system tests (`tests/system`): the reference application against Mosquitto, through tiny-test-harness, with its IDevID in a SoftHSM2 token and the PoC's reconciling cloud; `iotc-ref-simple` for the simple model's (`tests/system/simple`); and the forwarder's (`test_forwarder.py`) with the `fwd` preset's build, a local Mosquitto between it and the sensors |
| `memory` | Mbed TLS's pool on 64-bit Linux holds what a connection needs, with small certificates and with the largest documented, and says so when a server's are too large (`tls_memory`), over TLS 1.2 and 1.3; and the same for the build with small TLS records (`IOTC_TLS_SMALL_RECORDS`), whose server must keep to them (`scripts/memory.sh`). MQTT 5 only |
| `tpm` | The system tests again, with the IDevID in a tpm2-pkcs11 token on a software TPM (swtpm and tpm2-abrmd; `IOTC_TOKEN=tpm`), as on the Raspberry Pi. MQTT 5 only |
| `emqx` | Not among the default steps: the system tests marked `emqx` (connecting, messages, the access rules, reconciliation) against EMQX instead of Mosquitto (`IOTC_BROKER=emqx`), for both MQTT versions. CI runs it as a job of its own, `emqx`; `scripts/check.sh emqx` runs it locally |
| `sanitizers` | Not among the default steps: the unit tests and the system tests again, on builds with the address, leak and undefined behaviour sanitizers (presets `asan`, `asan311` and `asan-fwd`); a report about the device fails the test that ran it. CI runs it as a job of its own, `sanitizers` |
| `hostile` | Not among the default steps: the hostile server's random mutations (`tests/system/test_hostile_server.py`) on the sanitizer builds, for `IOTC_HOSTILE_SEEDS` seeds (50) from `IOTC_HOSTILE_SEED_BASE` (0), for both MQTT versions. The workflow `nightly` runs 60 from a new base each night |
| `fwlto` | Not among the default steps: the step `firmware`'s tests on a firmware optimised at link time (`IOTC_LTO`). The workflow `nightly` runs it, and it is run before a release |
| `firmware` | The reference firmware for QEMU's mps2-an386 with its boot loader, and its tests (`tests/firmware`): a signed update, its way back and power cuts among them. In eight parts at the same time |
| `linux` | The Linux device in QEMU, and its tests (`tests/linux_vm`): a small Debian with systemd, the shipped unit and `iotc-ref`; reboots, hangs, power cuts, a full disk, a signed update and its way back, a cloud that falls silent, and the key in a TPM. In four parts at the same time. MQTT 5 only. Several times slower on a machine without KVM |

The builds, the unit tests, `levels` and the static analysis run twice:
for MQTT 5, the default (presets `gcc` and `clang`), and for the MQTT 3.1.1
build on coreMQTT 2.3.1 (presets `gcc311` and `clang311`; CMake's
`IOTC_MQTT_V311`). Each step's output is in `build/check-<step>.log`.

The forwarding module (`IOTC_FWD`, MQTT 5 and Linux only) is in the `gcc`
and `clang` builds for its unit tests. The `fwd` preset builds `iotc-ref`
with the client sizes the forwarder's defaults need
(`config/iotc_fwd_config.h`), and `iotc-ref --forwarder FILE` runs it. For a
site's gateway, a draft, `--site-dir DIR` leaves the site's domains in files
([docs/site-contract.md](docs/site-contract.md)).

The device's memory is measured apart from `check.sh`, before a release:
`scripts/memory.sh firmware` (MEM-1, MEM-4, MEM-6, in QEMU). `scripts/size.sh` with no argument gives
the code size of every configuration, TLS 1.3 and the registration module
among them, beside MEM-2.

A device built for a UART logs numbers only. To read its log:

```sh
scripts/log_decode.py capture.txt
```

## Layout

```
include/iotc/     the public API
pal/include/      the platform layer's interface, and the log contract's numbers
pal/common/       code for platform layers: log names, compact log records, the store on LittleFS
pal/linux/        the Linux platform layer: sockets, proxy, resolver, storage
pal/freertos/     the FreeRTOS platform layer, on FreeRTOS-Plus-TCP, its token and its store
src/core/         the core
src/identity/     the IDevID: PKCS#11, and the PSA driver that signs with it
src/tls/          the TLS transport and Mbed TLS's pool; config/: trim, the default, and test
src/profiles/     cloud profiles: generic, AWS IoT Core
src/reg/          the registration module
src/recon/        configuration reconciliation, the default configuration model
src/cfg_simple/   the simple configuration model, for teaching
src/json/         the JSON writer, and the reader on coreJSON
src/health/       the health report's module: how the device is, for the cloud
src/fwd/          the forwarding module: the local leg, rules, the forwarder, its Linux part
app/              the reference application, for Linux (iotc-ref, iotc-ref-simple) and FreeRTOS
firmware/, boards/  the reference firmware, its boot loader (MCUboot), and its boards: QEMU's mps2-an386; the NUCLEO's harness file; the Linux device in QEMU
config/           build-time settings for a product: the forwarder's build
patches/          our fixes to the libraries, which scripts/fetch.sh applies (UP-5, UP-10, UP-18)
api/              the device–cloud contract
tests/unit/       unit tests, and the fake platform layer
tests/system/     system tests with tiny-test-harness, on Linux
tests/firmware/   the firmware's tests and measurements, in QEMU
tests/linux_vm/   the Linux device's tests, in QEMU
tests/fuzz/       fuzz targets and their seeds
tests/size/       the code-size build (MEM-2)
tests/log/        a compact log and its decoding
scripts/          check.sh, changed.sh, build.sh, device-tests.sh, unit-tests.sh, tour.sh, fetch.sh, podman.sh, linux-vm.sh, memory.sh, size.sh, coverage.py, log_decode.py, check_log_contract.py
```

[docs/architecture.md](docs/architecture.md), section 3, describes
the same layout in a few more words.

## Licence

The client is licensed under the [Apache License, Version 2.0](LICENSE).
The libraries it uses keep their own licences: coreMQTT, coreJSON, the
FreeRTOS kernel, FreeRTOS-Plus-TCP and Unity are MIT, Mbed TLS and
TF-PSA-Crypto Apache-2.0 or GPL-2.0-or-later, MCUboot Apache-2.0, littlefs BSD-3-Clause.
