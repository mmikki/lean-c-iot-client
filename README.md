# lean-c-iot-client

A small MQTT client in C for IoT devices: MQTT over TLS with an IEEE
802.1AR device identity behind PKCS#11, on Linux and FreeRTOS, in a strict
event loop with no dynamic allocation.

**Status:** being built. The design is done, and the code follows it step by
step ([docs/api-design.md](docs/api-design.md), section 10). Nothing is
usable yet.

## Documents

| Document | What it holds |
|---|---|
| [docs/requirements.md](docs/requirements.md) | What the client must do, and the owner's decisions |
| [docs/architecture.md](docs/architecture.md) | How it is built: the event loop, TLS, identity, the platform layer, decisions and risks |
| [docs/api-design.md](docs/api-design.md) | The public API, the modules, and how they are tested |
| [docs/client-plan.md](docs/client-plan.md) | Why authorization, registration and configuration work as they do |
| [docs/log-events.md](docs/log-events.md) | The log events: the contract the system tests read |
| [docs/forwarder-guide.md](docs/forwarder-guide.md) | The forwarder, for the integrator: build, local file, local broker, sizing, diagnostics |
| [docs/cloud-guide.md](docs/cloud-guide.md) | The cloud's side, for its builders: authorization, the registration handler, configuration, monitoring |
| [api/asyncapi.yaml](api/asyncapi.yaml) | The device–cloud interface, with its JSON Schemas in [api/schemas/](api/schemas/) |
| [docs/upstream-issues.md](docs/upstream-issues.md) | Problems found in the libraries the client uses |
| [poc/](poc/) | The proofs of concept and the spike that settled the design |

## Building and checking

Everything runs in a container, so the only requirement is
[Podman](https://podman.io/docs/installation).

```sh
scripts/check.sh                    # every check, as CI runs it
scripts/check.sh unit               # only the unit tests
scripts/podman.sh cmake --preset gcc && scripts/podman.sh cmake --build --preset gcc
```

GitHub Actions runs `scripts/check.sh` in the same container on every push
to main and every pull request ([.github/workflows/check.yml](.github/workflows/check.yml)),
and keeps the step logs as the run's `check-logs` artifact.

`scripts/check.sh` fetches the pinned libraries (`scripts/fetch.sh`), then
runs:

| Step | What |
|---|---|
| `api` | `api/check_api.py`: the schemas, their examples, references, and the AsyncAPI document against AsyncAPI's JSON Schema |
| `asyncapi` | AsyncAPI's own CLI validates `api/asyncapi.yaml` |
| `gcc`, `clang` | Builds with both compilers, warnings as errors; and the release build, with the default Mbed TLS configuration (preset `release`) |
| `unit` | The unit tests, with Unity and a fake platform layer |
| `levels` | The core compiles at every build-time log level |
| `decoder` | `scripts/log_decode.py` decodes `tests/log/compact.txt` as expected |
| `cppcheck`, `tidy` | Static analysis |
| `system` | The system tests (`tests/system`): the reference application against Mosquitto, through tiny-test-harness, with its IDevID in a SoftHSM2 token; and the forwarder's (`test_forwarder.py`) with the `fwd` preset's build, a local Mosquitto between it and the sensors |
| `tpm` | The system tests again, with the IDevID in a tpm2-pkcs11 token on a software TPM (swtpm and tpm2-abrmd; `IOTC_TOKEN=tpm`), as on the Raspberry Pi. MQTT 5 only |
| `firmware` | The reference firmware for QEMU's mps2-an386, and its tests (`tests/firmware`) |

The builds, the unit tests, `levels` and the static analysis run twice:
for MQTT 5, the default (presets `gcc` and `clang`), and for the MQTT 3.1.1
build on coreMQTT 2.3.1 (presets `gcc311` and `clang311`; CMake's
`IOTC_MQTT_V311`). Each step's output is in `build/check-<step>.log`.

The forwarding module (`IOTC_FWD`, MQTT 5 and Linux only) is in the `gcc`
and `clang` builds for its unit tests. The `fwd` preset builds `iotc-ref`
with the client sizes the forwarder's defaults need
(`config/iotc_fwd_config.h`), and `iotc-ref --forwarder FILE` runs it.

A device built for a UART logs numbers only. To read its log:

```sh
scripts/log_decode.py capture.txt
```

## Layout

```
include/iotc/     the public API
pal/include/      the platform layer's interface, and the log contract's numbers
pal/common/       code for platform layers: log names, compact log records
src/core/         the core
src/profiles/     cloud profiles: generic, AWS IoT Core
src/tls/config/   Mbed TLS's settings: trim, the default, and test, with a server for unit tests
src/fwd/          the forwarding module: the local leg, rules, the forwarder, its Linux part
config/           build-time settings for a product: the forwarder's build
patches/          the change TF-PSA-Crypto needs for the PKCS#11 driver (UP-5)
api/              the device–cloud contract
tests/unit/       unit tests, and the fake platform layer
tests/log/        a compact log and its decoding
scripts/          fetch.sh, check.sh, podman.sh, log_decode.py
```

[docs/architecture.md](docs/architecture.md), section 3, has the full
layout as it will grow.
