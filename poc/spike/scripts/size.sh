#!/bin/sh
# The spike's code size on a Cortex-M4 at -Os (MEM-2), for each Mbed TLS
# configuration (size/). In the container:
#   scripts/podman.sh scripts/size.sh            # all five
#   scripts/podman.sh scripts/size.sh trim       # one
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
for config in ${1:-trim trim-tls12 trim-restartable trim-tls12-restartable default}; do
    dir=build/m4-$config
    cmake -S size -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DSPIKE_CONFIG="$config" \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/size/arm-none-eabi.cmake" >/dev/null
    cmake --build "$dir" >/dev/null
    echo "Cortex-M4, -Os, Mbed TLS configuration '$config' (bytes):"
    python3 size/mapsize.py "$dir/spike-size.map"
done
