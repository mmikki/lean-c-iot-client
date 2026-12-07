#!/bin/sh
# Build the spike's client as FreeRTOS firmware for QEMU's mps2-an385
# (freertos/), with each Mbed TLS configuration: build/fw-trim and
# build/fw-default, with the small network configuration; and
# build/fw-trim-netdemo, with PoC-1's (MEM-6); and build/fw-trim-restartable,
# with restartable ECC (README, finding 14). In the container:
#   scripts/podman.sh scripts/build-freertos.sh          # all four
#   scripts/podman.sh scripts/build-freertos.sh trim     # one
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
for build in ${1:-trim default trim-netdemo trim-restartable}; do
    config=${build%-netdemo}
    net=small
    [ "$config" = "$build" ] || net=demo
    cmake -S freertos -B "build/fw-$build" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
        -DSPIKE_CONFIG="$config" -DSPIKE_NET="$net" \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/freertos/arm-none-eabi.cmake" >/dev/null
    cmake --build "build/fw-$build"
done
