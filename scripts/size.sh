#!/bin/sh
# The client's code size on a Cortex-M4 at -Os (MEM-2; tests/size), for
# MEM-2's configuration, TLS 1.2 (tls12), and with TLS 1.3 too (tls13);
# tls12+recon adds the registration module with the reconciled
# configuration model, and tls12+reg with the simple one, on their own
# line (REG-1), and tls12+health the health report (HLT-1), and
# tls12+modem that with the part about the modem (HLT-6); fwd
# measures the forwarding module's (FWD-1). MEM-2's configuration, tls12,
# fails when over its budgets (mapsize.py --check; check.sh's step size).
# lto compares MEM-2's configuration with link-time optimisation.
# In the container, which has arm-none-eabi-gcc and newlib-nano:
#   scripts/podman.sh scripts/size.sh
set -eu
cd "$(dirname "$0")/.."
# fwd: the forwarding module's own line (FWD-1), its objects alone: the
# portable part on a Cortex-M4 at -Os, and the Linux part on the host. The
# coreMQTT functions its local leg calls are not counted.
if [ "${1:-}" = fwd ]; then
    inc="-Iinclude -Iinclude/iotc/recon -Ipal/include -Ipal/linux -Isrc/fwd -Isrc/coremqtt
         -Ithird_party/coremqtt/source/include -Ithird_party/coremqtt/source/interface
         -Ithird_party/mbedtls/tf-psa-crypto/include -Ithird_party/mbedtls/tf-psa-crypto/drivers/builtin/include"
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
# lto: what link-time optimisation (IOTC_LTO) saves, for MEM-2's
# configuration. The map can't tell the parts apart then, so the programs
# whole are compared, and it must save.
if [ "${1:-}" = lto ]; then
    for lto in OFF ON; do
        cmake -S tests/size -B build/m4-lto-$lto -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DIOTC_SIZE_CONFIG=tls12 \
            -DIOTC_LTO=$lto -DCMAKE_TOOLCHAIN_FILE="$PWD/tests/size/arm-none-eabi.cmake" >/dev/null
        cmake --build build/m4-lto-$lto --target iotc-size.elf >/dev/null
    done
    flash() { arm-none-eabi-size "build/m4-lto-$1/iotc-size.elf" | awk 'NR == 2 { print $1 + $2 }'; }
    off=$(flash OFF) on=$(flash ON)
    echo "Cortex-M4, -Os, tls12, the whole program: $off B, with link-time optimisation $on B, $((off - on)) B less"
    [ "$on" -lt "$off" ]
    exit
fi
for config in ${1:-tls12 tls13 tls12+recon tls12+reg tls12+health tls12+modem}; do
    dir=build/m4-$config reg=OFF recon=OFF health=OFF modem=OFF
    case $config in *+reg) reg=ON ;; *+recon) recon=ON ;; *+health) health=ON ;; *+modem) health=ON modem=ON ;; esac
    cmake -S tests/size -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DIOTC_SIZE_CONFIG="${config%+*}" \
        -DIOTC_SIZE_REG=$reg -DIOTC_SIZE_RECON=$recon -DIOTC_SIZE_HEALTH=$health -DIOTC_SIZE_MODEM=$modem \
        -DCMAKE_TOOLCHAIN_FILE="$PWD/tests/size/arm-none-eabi.cmake" >/dev/null
    cmake --build "$dir" --target iotc-size.elf >/dev/null
    echo "Cortex-M4, -Os, $config (bytes):"
    check=""
    [ "$config" = tls12 ] && check=--check
    python3 tests/size/mapsize.py "$dir/iotc-size.map" $check
done
