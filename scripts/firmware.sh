#!/bin/sh
# Build the firmware for QEMU's mps2-an386 (firmware/, api-design.md,
# section 17) into build/fw. In the container:
#   scripts/podman.sh scripts/firmware.sh
# With --configure, only configure it: build/fw/compile_commands.json is
# what scripts/check.sh's cppcheck and tidy read.
# With IOTC_LTO=1, the client is optimised at link time, into build/fw-lto.
set -eu
cd "$(dirname "$0")/.."
fw=build/fw lto=OFF
[ "${IOTC_LTO:-0}" != 1 ] || { fw=build/fw-lto; lto=ON; }
# As scripts/build.sh does: one at a time, and the day as the build time.
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(($(date +%s) / 86400 * 86400))}"
mkdir -p build
exec 9>"build/.lock-${fw#build/}"
flock 9
cmake -S firmware -B "$fw" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DIOTC_LTO=$lto \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/boards/mps2-an386/arm-none-eabi.cmake" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON >/dev/null
[ "${1:-}" = --configure ] || cmake --build "$fw"
