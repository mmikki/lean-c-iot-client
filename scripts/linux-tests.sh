#!/bin/sh
# The tests of the emulated Linux device (tests/linux_vm), in parts at the same time, each in
# a container of its own: most of their time is waiting for a device that
# starts. On the host, after scripts/linux-vm.sh:
#   scripts/linux-tests.sh [pytest's options]
# IOTC_PARTS sets how many, 4 by default: each device has 512 MB and two
# processors.
set -eu
cd "$(dirname "$0")/.."
parts=${IOTC_PARTS:-4}
# Once, before the parts: the container's image, if it has to be built.
scripts/podman.sh true
rm -f build/linux-vm-*.log
n=1 pids=
while [ "$n" -le "$parts" ]; do
    IOTC_KVM=1 scripts/podman.sh env IOTC_PART="$n/$parts" TTH_JOURNAL="build/linux-vm-$n.db" \
        python3 -m pytest -p no:cacheprovider -q --durations=5 tests/linux_vm "$@" > "build/linux-vm-$n.log" 2>&1 &
    pids="$pids $!"
    n=$((n + 1))
done
failed=0 n=1
for pid in $pids; do
    wait "$pid" || failed=1
    echo "--- part $n of $parts"
    cat "build/linux-vm-$n.log"
    n=$((n + 1))
done
exit $failed
