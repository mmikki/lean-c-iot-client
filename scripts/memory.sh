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
# IOTC_SMALL_RECORDS=1 measures the build with small TLS records (TLS-9)
# instead, in build/fw-measure-small.
#   scripts/memory.sh firmware
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
if [ "${1:-}" = firmware ]; then
    exec scripts/podman.sh sh -c '
        set -e
        small="'"${IOTC_SMALL_RECORDS:-0}"'"; fw=build/fw-measure; option=OFF
        [ "$small" != 1 ] || { fw=build/fw-measure-small; option=ON; }
        cmake -S firmware -B $fw -DIOTC_TLS_SMALL_RECORDS=$option -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
            -DCMAKE_TOOLCHAIN_FILE=$PWD/boards/mps2-an386/arm-none-eabi.cmake -DIOTC_FW_MEASURE=ON \
            -DIOTC_FW_TLS_POOL="'"${IOTC_FW_TLS_POOL:-}"'" >/dev/null
        cmake --build $fw --target iotc_ref.axf >/dev/null
        rm -f build/fw-memory.json
        IOTC_FW=$fw IOTC_SMALL_RECORDS=$small IOTC_FW_MEASURE=1 MEM4_RECONNECTS="'"${MEM4_RECONNECTS:-1000}"'" \
            MEASURE_OUT=build/fw-memory.json TTH_JOURNAL=build/fw-memory.db \
            python3 -m pytest -p no:cacheprovider -q tests/firmware/test_memory.py tests/firmware/test_hostile.py
        python3 tests/firmware/memory_report.py build/fw-memory.json $fw/iotc_ref.map'
fi
# The default build, then the one with small TLS records (TLS-9), into build/measure-small.
scripts/podman.sh sh -c '
    set -e
    for small in 0 1; do
        dir=build/measure; tests=tests/system/test_memory.py; option=OFF; name=memory
        [ $small = 0 ] || { dir=build/measure-small; tests="$tests tests/system/test_records.py"; option=ON; name=memory-small; }
        cmake --preset measure -B $dir -DIOTC_TLS_SMALL_RECORDS=$option >/dev/null && cmake --build $dir --target iotc-ref >/dev/null
        rm -f build/$name.json
        IOTC_MEASURE=1 IOTC_SMALL_RECORDS=$small IOTC_REF=$dir/iotc-ref MEASURE_OUT=build/$name.json \
            TTH_JOURNAL=build/$name.db python3 -m pytest -p no:cacheprovider -q $tests
        python3 -c "
import json, sys
r = json.load(open(sys.argv[1]))
print(\"bytes          pool peak  blocks  peak+headers  pool   stack: init  loop\")
for k, v in sorted(r.items()):
    print(f\"{k:<12} {v[\"pool_peak\"]:>10} {v[\"pool_blocks\"]:>7} {v[\"pool_needed\"]:>13} {v[\"pool_size\"]:>6} {v[\"stack_init\"]:>12} {v[\"stack\"]:>5}\")
" build/$name.json
    done'
