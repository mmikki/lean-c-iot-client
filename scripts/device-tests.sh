#!/bin/sh
# The tests of a device, the reference application (tests/system) or an
# emulated one, the firmware (tests/firmware) or the Linux system
# (tests/linux_vm), in parts at the same time, each in a container of
# its own: most of their time is waiting. Each part
# takes the next test that none has taken (tests/parts.py), so they end at
# about the same time. On the host, after building the application, or
# after scripts/firmware.sh or scripts/linux-vm.sh:
#   scripts/device-tests.sh firmware|linux_vm [pytest's options]
#   scripts/device-tests.sh system PRESET [NAME=value ...] [pytest's options]
# The second runs PRESET's application, with these variables set.
# IOTC_PARTS sets how many parts. By default 8 for the system tests and the
# firmware's, whose device mostly waits; 6 for the Linux device, which has
# 512 MB and two processors, or 4 without KVM, where it takes much more; and 4
# with EMQX. IOTC_FW names the firmware's build, build/fw by default.
set -eu
cd "$(dirname "$0")/.."
suite=$1
shift
kvm=0 many=4 vars="IOTC_FW=${IOTC_FW:-build/fw}" out=build/$suite san=0
case "$suite" in
firmware) many=8 ;;
linux_vm)
    kvm=1
    [ ! -w /dev/kvm ] || many=6
    ;;
system)
    preset=$1
    shift
    many=8
    out=build/system-$preset
    vars="IOTC_REF=build/$preset/iotc-ref"
    case "$preset" in *311) vars="$vars IOTC_MQTT_V311=1" ;; esac
    case "$preset" in *fwd) vars="$vars IOTC_FWD=1" ;; esac
    case "$preset" in asan*) san=1 ;; esac
    while :; do
        case "${1:-}" in IOTC_BROKER=emqx) many=4 ;; esac
        case "${1:-}" in
        IOTC_BROKER=* | IOTC_TOKEN=*) out=$out-${1#*=} vars="$vars $1" ;;
        IOTC_*=*) vars="$vars $1" ;;
        *) break ;;
        esac
        shift
    done
    ;;
*) echo "no such tests: $suite" >&2; exit 2 ;;
esac
parts=${IOTC_PARTS:-$many}
taken=$out-taken
# Once, before the parts: the container's image, if it has to be built.
scripts/podman.sh true
rm -rf "$out"-[0-9]*.log "$out"-[0-9]*.xml "$taken"
mkdir -p "$taken"
n=1 pids=
while [ "$n" -le "$parts" ]; do
    reports=
    if [ "$san" = 1 ]; then
        # A folder for each part: a report is named by its process's number,
        # which another part's can have too, and is the running test's.
        logs=$out-san-$n
        rm -rf "$logs"
        mkdir -p "$logs"
        reports="IOTC_SANITIZER_LOGS=/work/$logs ASAN_OPTIONS=log_path=/work/$logs/asan:detect_leaks=1"
        reports="$reports UBSAN_OPTIONS=log_path=/work/$logs/ubsan:print_stacktrace=1"
    fi
    # shellcheck disable=SC2086  # words
    IOTC_KVM=$kvm scripts/podman.sh env PYTHONPATH=tests $vars $reports IOTC_TAKEN="$taken" TTH_JOURNAL="$out-$n.db" \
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
# shellcheck disable=SC2086
all=$(scripts/podman.sh env $vars python3 -m pytest -p no:cacheprovider -q --collect-only "tests/$suite" "$@" | grep -c '::')
ran=$(cat "$out"-[0-9]*.xml | grep -o '<testcase ' | wc -l)
echo "--- $ran of $all tests ran"
[ "$ran" -ge "$all" ] && [ "$all" -gt 0 ] || failed=1
exit $failed
