#!/bin/sh
# The client's code size on a Cortex-M4 at -Os (MEM-2; tests/size), for
# MEM-2's configuration, TLS 1.2 (tls12), and with TLS 1.3 too (tls13).
# Needs arm-none-eabi-gcc and newlib-nano, which the spike's container
# has (poc/spike/Containerfile), not this one:
#   podman run --rm -v "$PWD":/work:Z -w /work lean-iotc-spike scripts/size.sh
set -eu
cd "$(dirname "$0")/.."
for config in ${1:-tls12 tls13}; do
    dir=build/m4-$config
    cmake -S tests/size -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DIOTC_SIZE_CONFIG="$config" \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/tests/size/arm-none-eabi.cmake" >/dev/null
    cmake --build "$dir" --target iotc-size.elf >/dev/null
    echo "Cortex-M4, -Os, $config (bytes):"
    python3 tests/size/mapsize.py "$dir/iotc-size.map"
done
