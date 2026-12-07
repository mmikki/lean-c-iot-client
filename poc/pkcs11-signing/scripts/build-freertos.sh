#!/bin/sh
# Build the FreeRTOS firmware (PoC-1, part 3) with Mbed TLS 4. Run in the
# container:  scripts/podman.sh scripts/build-freertos.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch-mbedtls.sh
scripts/fetch-freertos.sh
cmake -S freertos -B build/fw -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/freertos/arm-none-eabi.cmake" >/dev/null
cmake --build build/fw
