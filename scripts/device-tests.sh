#!/bin/sh
# The tests of an emulated device, the firmware (tests/firmware) or the Linux
# system (tests/linux_vm), in parts at the same time, each in a container of
# its own: most of their time is waiting for a device that starts. Each part
# takes the next test that none has taken (tests/parts.py), so they end at
# about the same time. On the host, after scripts/firmware.sh or
# scripts/linux-vm.sh:
#   scripts/device-tests.sh firmware|linux_vm [pytest's options]
# IOTC_PARTS sets how many, 4 by default: each Linux device has 512 MB and two
# processors. IOTC_FW names the firmware's build, build/fw by default.
set -eu
cd "$(dirname "$0")/.."
suite=$1
shift
case "$suite" in
firmware) kvm=0 ;;
linux_vm) kvm=1 ;;
*) echo "no such tests: $suite" >&2; exit 2 ;;
esac
parts=${IOTC_PARTS:-4}
out=build/$suite
taken=$out-taken
# Once, before the parts: the container's image, if it has to be built.
scripts/podman.sh true
rm -rf "$out"-[0-9]*.log "$out"-[0-9]*.xml "$taken"
mkdir -p "$taken"
n=1 pids=
while [ "$n" -le "$parts" ]; do
    IOTC_KVM=$kvm scripts/podman.sh env PYTHONPATH=tests IOTC_FW="${IOTC_FW:-build/fw}" IOTC_TAKEN="$taken" TTH_JOURNAL="$out-$n.db" \
        python3 -m pytest -p no:cacheprovider -p parts -q --durations=5 --junit-xml="$out-$n.xml" \
        "tests/$suite" "$@" > "$out-$n.log" 2>&1 &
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
    cat "$out-$n.log"
    n=$((n + 1))
done
# Every test that was collected was taken, and reported by the part that took it.
all=$(scripts/podman.sh python3 -m pytest -p no:cacheprovider -q --collect-only "tests/$suite" "$@" | grep -c '::')
ran=$(cat "$out"-[0-9]*.xml | grep -o '<testcase ' | wc -l)
echo "--- $ran of $all tests ran"
[ "$ran" -ge "$all" ] && [ "$all" -gt 0 ] || failed=1
exit $failed
