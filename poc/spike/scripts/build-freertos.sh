#!/bin/sh
# Build the spike's client as FreeRTOS firmware for QEMU's mps2-an385
# (freertos/), with each Mbed TLS configuration: build/fw-trim and
# build/fw-default. In the container:
#   scripts/podman.sh scripts/build-freertos.sh          # both
#   scripts/podman.sh scripts/build-freertos.sh trim     # one
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
for config in ${1:-trim default}; do
    cmake -S freertos -B "build/fw-$config" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
        -DSPIKE_CONFIG="$config" -DCMAKE_TOOLCHAIN_FILE="$PWD/freertos/arm-none-eabi.cmake" >/dev/null
    cmake --build "build/fw-$config"
done
