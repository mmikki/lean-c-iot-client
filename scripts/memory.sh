#!/bin/sh
# Memory on Linux (api-design.md, section 14, 5d): Mbed TLS's pool peak and
# the reference application's stack, over a TLS 1.2 and a TLS 1.3
# connection, from the measurement build (the measure preset, IOTC_MEASURE)
# and tests/system/test_memory.py. A first figure for MEM-1 and
# IOTC_TLS_POOL: x86-64's words are twice a Cortex-M4's. Run on the host:
#   scripts/memory.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
scripts/podman.sh sh -c '
    set -e
    cmake --preset measure >/dev/null && cmake --build --preset measure >/dev/null
    rm -f build/memory.json
    IOTC_MEASURE=1 IOTC_REF=build/measure/iotc-ref MEASURE_OUT=build/memory.json TTH_JOURNAL=build/memory.db \
        python3 -m pytest -p no:cacheprovider -q tests/system/test_memory.py
    python3 -c "
import json
r = json.load(open(\"build/memory.json\"))
print(\"bytes        pool peak  blocks  peak+headers  pool   stack: init  loop\")
for k, v in sorted(r.items()):
    print(f\"{k:<10} {v[\"pool_peak\"]:>10} {v[\"pool_blocks\"]:>7} {v[\"pool_needed\"]:>13} {v[\"pool_size\"]:>6} {v[\"stack_init\"]:>12} {v[\"stack\"]:>5}\")
"'
