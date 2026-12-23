#!/bin/sh
# The tests of the emulated Linux device (tests/linux_vm), in parts at the
# same time, each in a container of its own: most of their time is waiting
# for a device that starts. Each part takes the next test that none has
# taken, so they end at about the same time. On the host, after
# scripts/linux-vm.sh:
#   scripts/linux-tests.sh [pytest's options]
# IOTC_PARTS sets how many, 4 by default: each device has 512 MB and two
# processors.
set -eu
cd "$(dirname "$0")/.."
parts=${IOTC_PARTS:-4}
taken=build/linux-vm-taken
# Once, before the parts: the container's image, if it has to be built.
scripts/podman.sh true
rm -rf build/linux-vm-*.log "$taken"
mkdir -p "$taken"
n=1 pids=
while [ "$n" -le "$parts" ]; do
    IOTC_KVM=1 scripts/podman.sh env IOTC_TAKEN="$taken" TTH_JOURNAL="build/linux-vm-$n.db" \
        python3 -m pytest -p no:cacheprovider -q --durations=5 --junit-xml="build/linux-vm-$n.xml" \
        tests/linux_vm "$@" > "build/linux-vm-$n.log" 2>&1 &
    pids="$pids $!"
    n=$((n + 1))
done
failed=0 n=1
for pid in $pids; do
    code=0
    wait "$pid" || code=$?
    # 5: it had no test left to take. That every test ran is checked below.
    [ "$code" = 0 ] || [ "$code" = 5 ] || failed=1
    echo "--- part $n of $parts"
    cat "build/linux-vm-$n.log"
    n=$((n + 1))
done
# Every test that was collected was taken, and reported by the part that took it.
all=$(scripts/podman.sh python3 -m pytest -p no:cacheprovider -q --collect-only tests/linux_vm "$@" | grep -c '::')
ran=$(cat build/linux-vm-[0-9]*.xml | grep -o '<testcase ' | wc -l)
echo "--- $ran of $all tests ran"
[ "$ran" -ge "$all" ] && [ "$all" -gt 0 ] || failed=1
exit $failed
