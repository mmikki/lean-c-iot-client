#!/bin/sh
# Build the firmware for QEMU's mps2-an386 (firmware/, api-design.md,
# section 17) into build/fw. In the container:
#   scripts/podman.sh scripts/firmware.sh
set -eu
cd "$(dirname "$0")/.."
cmake -S firmware -B build/fw -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/boards/mps2-an386/arm-none-eabi.cmake" >/dev/null
cmake --build build/fw
