#!/bin/sh
# Build poc-mqtt for Linux twice: build/mqtt5 with coreMQTT 5.0.2 (MQTT 5,
# the default) and build/mqtt3 with coreMQTT 2.3.1 (MQTT 3.1.1). Then
# measure code size for a Cortex-M4 (PoC-2, question 5). In the container:
#   scripts/podman.sh scripts/build.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
for v in 5 3; do
    cmake -S . -B "build/mqtt$v" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DPOC_MQTT="$v" >/dev/null
    cmake --build "build/mqtt$v"
done
scripts/size.sh
