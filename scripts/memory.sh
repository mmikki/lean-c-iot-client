#!/bin/sh
# Memory on Linux (api-design.md, section 14, 5d): Mbed TLS's pool peak and
# the reference application's stack, over a TLS 1.2 and a TLS 1.3
# connection, from the measurement build (the measure preset, IOTC_MEASURE)
# and tests/system/test_memory.py. A first figure for MEM-1 and
# IOTC_TLS_POOL: x86-64's words are twice a Cortex-M4's. Run on the host:
#   scripts/memory.sh
#
# With "firmware", the device's figures (section 17, 7e): the measurement
# firmware (IOTC_FW_MEASURE, in build/fw-measure) in QEMU's Cortex-M4,
# tests/firmware/test_memory.py, test_hostile.py, whose sessions with a
# hostile server must leave no memory behind, and memory_report.py's
# MEM-1, MEM-4, MEM-6 and the PAL's code. MEM4_RECONNECTS sets MEM-4's
# reconnects (1,000), and IOTC_FW_TLS_POOL the pool, in bytes.
#   scripts/memory.sh firmware
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
if [ "${1:-}" = firmware ]; then
    exec scripts/podman.sh sh -c '
        set -e
        cmake -S firmware -B build/fw-measure -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
            -DCMAKE_TOOLCHAIN_FILE=$PWD/boards/mps2-an386/arm-none-eabi.cmake -DIOTC_FW_MEASURE=ON \
            -DIOTC_FW_TLS_POOL="'"${IOTC_FW_TLS_POOL:-}"'" >/dev/null
        cmake --build build/fw-measure --target iotc_ref.axf >/dev/null
        rm -f build/fw-memory.json
        IOTC_FW=build/fw-measure IOTC_FW_MEASURE=1 MEM4_RECONNECTS="'"${MEM4_RECONNECTS:-1000}"'" \
            MEASURE_OUT=build/fw-memory.json TTH_JOURNAL=build/fw-memory.db \
            python3 -m pytest -p no:cacheprovider -q tests/firmware/test_memory.py tests/firmware/test_hostile.py
        python3 tests/firmware/memory_report.py build/fw-memory.json build/fw-measure/iotc_ref.map'
fi
scripts/podman.sh sh -c '
    set -e
    cmake --preset measure >/dev/null && cmake --build --preset measure >/dev/null
    rm -f build/memory.json
    IOTC_MEASURE=1 IOTC_REF=build/measure/iotc-ref MEASURE_OUT=build/memory.json TTH_JOURNAL=build/memory.db \
        python3 -m pytest -p no:cacheprovider -q tests/system/test_memory.py
    python3 -c "
import json
r = json.load(open(\"build/memory.json\"))
print(\"bytes          pool peak  blocks  peak+headers  pool   stack: init  loop\")
for k, v in sorted(r.items()):
    print(f\"{k:<12} {v[\"pool_peak\"]:>10} {v[\"pool_blocks\"]:>7} {v[\"pool_needed\"]:>13} {v[\"pool_size\"]:>6} {v[\"stack_init\"]:>12} {v[\"stack\"]:>5}\")
"'
