#!/bin/sh
# The client's code size on a Cortex-M4 at -Os (MEM-2; tests/size), for
# MEM-2's configuration, TLS 1.2 (tls12), and with TLS 1.3 too (tls13);
# tls12+recon adds the registration module with the reconciled
# configuration model, and tls12+reg with the simple one, on their own
# line (REG-1); fwd
# measures the forwarding module's (FWD-1). MEM-2's configuration, tls12,
# fails when over its budgets (mapsize.py --check; check.sh's step size).
# In the container, which has arm-none-eabi-gcc and newlib-nano:
#   scripts/podman.sh scripts/size.sh
set -eu
cd "$(dirname "$0")/.."
# fwd: the forwarding module's own line (FWD-1), its objects alone: the
# portable part on a Cortex-M4 at -Os, and the Linux part on the host. The
# coreMQTT functions its local leg calls are not counted.
if [ "${1:-}" = fwd ]; then
    inc="-Iinclude -Ipal/include -Ipal/linux -Isrc/fwd -Isrc/coremqtt
         -Ithird_party/coremqtt/source/include -Ithird_party/coremqtt/source/interface"
    mkdir -p build/fwd-size
    for f in fwd local_leg rules; do
        arm-none-eabi-gcc -std=c99 -Os -mcpu=cortex-m4 -mthumb -ffunction-sections -fdata-sections $inc \
            -c src/fwd/$f.c -o build/fwd-size/$f.o
    done
    gcc -std=c99 -Os -D_GNU_SOURCE $inc -c src/fwd/fwd_linux.c -o build/fwd-size/fwd_linux.o
    echo "Cortex-M4, -Os, the forwarder's portable part (bytes):"
    arm-none-eabi-size -t build/fwd-size/fwd.o build/fwd-size/local_leg.o build/fwd-size/rules.o
    echo "x86-64, -Os, its Linux part (bytes):"
    size build/fwd-size/fwd_linux.o
    exit 0
fi
for config in ${1:-tls12 tls13 tls12+recon tls12+reg}; do
    dir=build/m4-$config reg=OFF recon=OFF
    case $config in *+reg) reg=ON ;; *+recon) recon=ON ;; esac
    cmake -S tests/size -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DIOTC_SIZE_CONFIG="${config%+*}" \
        -DIOTC_SIZE_REG=$reg -DIOTC_SIZE_RECON=$recon \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/tests/size/arm-none-eabi.cmake" >/dev/null
    cmake --build "$dir" --target iotc-size.elf >/dev/null
    echo "Cortex-M4, -Os, $config (bytes):"
    check=""
    [ "$config" = tls12 ] && check=--check
    python3 tests/size/mapsize.py "$dir/iotc-size.map" $check
done
