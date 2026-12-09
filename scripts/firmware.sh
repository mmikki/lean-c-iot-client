#!/bin/sh
# Build the firmware for QEMU's mps2-an386 (firmware/, api-design.md,
# section 17) into build/fw. In the container:
#   scripts/podman.sh scripts/firmware.sh
# With --configure, only configure it: build/fw/compile_commands.json is
# what scripts/check.sh's cppcheck and tidy read.
set -eu
cd "$(dirname "$0")/.."
cmake -S firmware -B build/fw -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/boards/mps2-an386/arm-none-eabi.cmake" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON >/dev/null
[ "${1:-}" = --configure ] || cmake --build build/fw
