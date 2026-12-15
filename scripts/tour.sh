#!/bin/sh
# The tour (docs/quick-start.md): build the reference application, run
# tests/system/test_tour.py against Mosquitto through tiny-test-harness,
# and show what happened: the timeline in the terminal, and a sequence
# diagram to open in a browser. Needs only Podman and git.
#
#   scripts/tour.sh            the reconciled configuration model, the default
#   scripts/tour.sh --simple   the simple one, for comparison
#                              (tests/system/simple/test_simple_tour.py)
#
# Writes build/tour/timeline.txt, build/tour/tour.html and build/tour/tour.mmd
# (Mermaid). The first run builds the container and fetches the libraries,
# which takes several minutes; later runs take seconds.
set -eu
cd "$(dirname "$0")/.."

test=tests/system/test_tour.py target=iotc-ref
case "${1:-}" in
    "") ;;
    --simple) test=tests/system/simple/test_simple_tour.py target=iotc-ref-simple ;;
    *) echo "usage: scripts/tour.sh [--simple]" >&2; exit 2 ;;
esac

echo "Fetching the pinned libraries..."
mkdir -p build
scripts/fetch.sh >build/tour-fetch.log 2>&1 || {
    echo "Fetching failed: see build/tour-fetch.log." >&2
    exit 1
}
mkdir -p build/tour
rm -f build/tour/tour.db build/tour/tour.db-wal build/tour/tour.db-shm

echo "Building the container (the first time only) and $target..."
scripts/podman.sh sh -c 'cmake --preset gcc >/dev/null 2>&1 && cmake --build --preset gcc --target "$1" >/dev/null' sh "$target" || {
    echo "The build failed: run 'scripts/podman.sh cmake --build --preset gcc' to see why." >&2
    exit 1
}

echo "Running the tour..."
status=0
scripts/podman.sh sh -c '
    TTH_JOURNAL=build/tour/tour.db python3 -m pytest -p no:cacheprovider -q "$1" | tail -n 1
    python3 -m tiny_test_harness build/tour/tour.db > build/tour/timeline.txt
    python3 -m tiny_test_harness.reports.sequence build/tour/tour.db test_tour -o build/tour/tour.html >/dev/null
    python3 -m tiny_test_harness.reports.sequence build/tour/tour.db test_tour --format mermaid \
        -o build/tour/tour.mmd >/dev/null
    grep -q "1 passed" build/tour/timeline.txt
' sh "$test" || status=1

cat build/tour/timeline.txt
echo
echo "The timeline is in build/tour/timeline.txt."
echo "Open build/tour/tour.html in a browser for the sequence diagram."
exit $status
