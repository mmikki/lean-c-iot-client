#!/bin/sh
# The unit tests of the presets named, all at the same time, after building
# each. The storage tests take most of the time, on one processor for each
# preset, so the presets wait for the slowest, not their sum. In the container:
#   scripts/podman.sh scripts/unit-tests.sh gcc gcc311
set -eu
cd "$(dirname "$0")/.."
for p in "$@"; do
    cmake --preset "$p"
    cmake --build --preset "$p"
done
pids=
for p in "$@"; do
    ctest --preset "$p" -j 2 > "build/unit-$p.log" 2>&1 &
    pids="$pids $!"
done
failed=0
for pid in $pids; do
    wait "$pid" || failed=1
done
for p in "$@"; do
    echo "--- $p"
    cat "build/unit-$p.log"
done
exit $failed
