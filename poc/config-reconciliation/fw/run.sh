#!/bin/sh
# The C spike's replay on QEMU's mps2-an386: records the traces, builds a
# firmware for each kind of device, and runs each in QEMU. In the
# container:
#   scripts/podman.sh poc/config-reconciliation/fw/run.sh [BUDGET_BYTES]
set -eu
cd "$(dirname "$0")/../../.."
out=build/recon-fw
python3 poc/config-reconciliation/fw/record.py "$out/traces" "${1:-1048576}"
cmake -S poc/config-reconciliation/fw -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/boards/mps2-an386/arm-none-eabi.cmake" -DRECON_TRACES="$PWD/$out/traces" >/dev/null
status=0
for trace in "$out"/traces/*.cbor; do
    kind=$(basename "$trace" .cbor)
    cmake --build "$out" --target "replay-$kind.axf" | grep -v "^\[" || true
    printf '%-12s ' "$kind"
    timeout 600 qemu-system-arm -machine mps2-an386 -cpu cortex-m4 -kernel "$out/replay-$kind.axf" \
        -display none -monitor none -serial stdio -semihosting-config enable=on,target=native \
        </dev/null || status=1
done
exit $status
