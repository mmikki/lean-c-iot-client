#!/bin/sh
# Build the FreeRTOS firmware (PoC-1, part 3): build/fw-4 with Mbed TLS 4
# and the stub token, build/fw-4.1 the same on the 4.1 LTS, build/fw-3.6 with Mbed TLS 3.6 and corePKCS11. Run in
# the container:  scripts/podman.sh scripts/build-freertos.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch-mbedtls.sh
scripts/fetch-freertos.sh
for v in 4 4.1 3.6; do
    cmake -S freertos -B "build/fw-$v" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DPOC_MBEDTLS="$v" \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/freertos/arm-none-eabi.cmake" >/dev/null
    cmake --build "build/fw-$v"
done
