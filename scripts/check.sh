#!/bin/sh
# Every check that a change must pass, as CI runs them: the device–cloud
# contract, builds with GCC and Clang at -Werror (and the release build, with
# the default Mbed TLS configuration), the unit tests, and static
# analysis (CODE-1, TEST-1, D-17); the unit tests' coverage of each source
# file, against its floor in scripts/coverage_floors.txt (scripts/coverage.py,
# MQTT 5 build only; its figures are in build/check-coverage.log); the core at every log level, the log
# decoder (LOG-3) and the log contract, whose three forms must agree
# (LOG-2, scripts/check_log_contract.py); the code size on a Cortex-M4 against MEM-2's budgets
# (scripts/size.sh tls12); the fuzz targets, briefly, with libFuzzer (SEC-1;
# IOTC_FUZZ_SECONDS each, 30 by default); the unit tests again on the client
# optimised at link time (IOTC_LTO), and what that saves (step lto); the reconciliation's proof of
# concept (poc/config-reconciliation), its model and the cloud the system
# tests use, on its Python device and again on the client's C device;
# the system tests, the reference
# application against Mosquitto through tiny-test-harness (TEST-2,
# tests/system), and again with the IDevID in a tpm2-pkcs11 token on a
# software TPM (R-5); that Mbed TLS's pool holds the largest certificates
# on 64-bit Linux, also in the build with small TLS records
# (scripts/memory.sh; the device's memory is measured before a release); the firmware for QEMU's mps2-an386 with its
# boot loader, and its tests (tests/firmware), whose own code (pal/freertos, firmware, boards) cppcheck
# and clang-tidy read from its build's compile commands; and the Linux device
# in QEMU, a whole system with the shipped systemd unit (tests/linux_vm;
# docs/api-design.md, sections 36, 38 and 45), with
# KVM if the machine has it, or several times slower. The system tests and
# the two devices' run in parts at the same time (scripts/device-tests.sh),
# and the unit tests, fuzz targets and clang-tidy several at once too. Each build and check
# is run for MQTT 5 and for the MQTT 3.1.1 build (MQTT-2), except the TPM's,
# the Linux device's and the forwarder's (IOTC_FWD), which are MQTT 5 only.
# The step emqx, not among the default ones, runs the system tests marked
# emqx against EMQX instead of Mosquitto (IOTC_BROKER=emqx, docs/api-design.md,
# section 27), for both MQTT versions: CI runs it as a job of its own, and it
# is run before a release.
# The step sanitizers, not among the default ones either, builds with the
# address, leak and undefined behaviour sanitizers (presets asan, asan311,
# asan-fwd), and runs the unit tests and the system tests on those builds:
# a report about the device fails the test that ran it
# (docs/test-strategy.md, section 6). CI runs it as a job of its own.
# The step hostile, not among the default ones, runs the hostile server's
# random mutations (tests/system/test_hostile_server.py) on the sanitizer
# builds for many seeds: IOTC_HOSTILE_SEEDS of them (50 by default) from
# IOTC_HOSTILE_SEED_BASE (0). The nightly workflow runs it from a new base
# each night; every change already runs four seeds in the system tests.
# The step fwlto, not among the default ones, runs the firmware's tests on a
# firmware built with IOTC_LTO. The nightly workflow runs it, and it is run
# before a release.
# With at least eight processor threads, steps run at the same time, in groups (below);
# IOTC_TOGETHER=0 or 1 chooses. Each step ends with its time.
# Run on the host; it uses the containers.
#   scripts/check.sh            all default steps
#   scripts/check.sh changed    those that the branch's changes can affect the most
#                               (scripts/changed.sh); CI runs them all
#   scripts/check.sh unit api   only these
#   scripts/check.sh emqx       the system tests against EMQX
#   scripts/check.sh sanitizers the unit and system tests under the sanitizers
#   scripts/check.sh hostile    many seeds of the hostile server's mutations
#   scripts/check.sh fwlto      the firmware's tests, optimised at link time
set -eu
cd "$(dirname "$0")/.."
run=scripts/podman.sh
asyncapi_cli=docker.io/asyncapi/cli:6.3.0
steps=${*:-api asyncapi gcc clang unit lto coverage levels decoder size fuzz poc cppcheck tidy system memory tpm firmware linux}
default=$(sed -n 's/^steps=\${\*:-\(.*\)}$/\1/p' scripts/check.sh)
# Steps at the same time, on a machine with the processors for it. GitHub's
# have four, and there each job runs its steps one after another.
together=${IOTC_TOGETHER:-$([ "$(getconf _NPROCESSORS_ONLN)" -ge 8 ] && echo 1 || echo 0)}
grouped=$together   # as $together changes from group to group
fuzz_s=${IOTC_FUZZ_SECONDS:-30}   # each target's run
seeds=${IOTC_HOSTILE_SEEDS:-50}   # the step hostile's, for each MQTT version
seed_base=${IOTC_HOSTILE_SEED_BASE:-0}
case "$seeds$seed_base" in *[!0-9]*) echo "IOTC_HOSTILE_SEEDS and IOTC_HOSTILE_SEED_BASE are numbers" >&2; exit 2 ;; esac
scripts/fetch.sh

if [ "$steps" = changed ]; then
    steps=$(scripts/changed.sh "$default")
    [ -n "$steps" ] || { echo "no step checks what changed: GitHub runs them all"; exit 0; }
    echo "for what changed: $steps"
    left=""
    for s in $default; do case " $steps " in *" $s "*) ;; *) left="$left $s" ;; esac; done
    echo "left to GitHub:  ${left:- none of the default steps}"
fi

mkdir -p build
rm -f build/check-*.failed
begun=$(date +%s)
one() { # name command...
    name=$1; shift
    t=$(date +%s)
    if "$@" >"build/check-$name.log" 2>&1; then how=passed; else how="FAILED (build/check-$name.log)"; : >"build/check-$name.failed"; fi
    printf '%-10s %s, %s s\n' "$name" "$how" $(($(date +%s) - t))
}
pids=""
step() {
    if [ "$together" = 1 ]; then
        one "$@" &
        pids="$pids $!"
    else
        one "$@"
    fi
}
system_tests() { # each suite in its own containers, with outputs of its own
    $run scripts/build.sh gcc gcc311 fwd || return 1   # nothing to do, if it was built below
    if [ "$together" != 1 ]; then
        scripts/device-tests.sh system gcc && scripts/device-tests.sh system gcc311 && scripts/device-tests.sh system fwd -k test_forwarder
        return
    fi
    scripts/device-tests.sh system gcc >build/system-gcc.log 2>&1 & a=$!
    scripts/device-tests.sh system gcc311 >build/system-gcc311.log 2>&1 & b=$!
    scripts/device-tests.sh system fwd -k test_forwarder >build/system-fwd.log 2>&1 & c=$!
    r=0
    wait $a || r=1
    wait $b || r=1
    wait $c || r=1
    cat build/system-gcc.log build/system-gcc311.log build/system-fwd.log
    return $r
}
run_steps() {
for s in "$@"; do
    case $s in
    api)      step api $run python3 api/check_api.py --asyncapi-schema /opt/asyncapi/3.0.0-without-id.json ;;
    asyncapi) step asyncapi sh -c 'for f in asyncapi.yaml asyncapi-recon.yaml asyncapi-simple.yaml; do podman run --rm -v "$PWD/api:/api:Z" -w /api "$1" validate "$f" || exit 1; done' sh "$asyncapi_cli" ;;
    gcc)      step gcc $run scripts/build.sh gcc gcc311 release measure ;;
    clang)    step clang $run scripts/build.sh clang clang311 ;;
    unit)     step unit $run scripts/unit-tests.sh gcc gcc311 ;;
    # The storage tests, the longest, link nothing that is optimised at link time.
    lto)      step lto $run sh -c 'cmake --preset lto && cmake --build --preset lto && ctest --preset lto -j "$(nproc)" -E "^test_store_lfs" && scripts/size.sh lto' ;;
    fwlto)    step fwlto sh -c '"$0" env IOTC_LTO=1 scripts/firmware.sh && IOTC_FW=build/fw-lto scripts/device-tests.sh firmware' $run ;;
    coverage) step coverage $run sh -c 'cmake --preset cov >/dev/null && cmake --build --preset cov && find build/cov -name "*.gcda" -delete && ctest --preset cov -j "$(nproc)" && python3 -I scripts/coverage.py build/cov' ;;
    levels)   step levels $run sh -c 'for v in 0 1; do m=coremqtt; [ $v = 1 ] && m=coremqtt3; for l in -1 0 1 2 3; do for f in src/core/*.c; do gcc -std=c99 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wundef -DIOTC_MQTT_V311=$v -DIOTC_LOG_LEVEL=$l -Iinclude -Ipal/include -Isrc/core -Ithird_party/$m/source/include -Ithird_party/$m/source/interface -Isrc/coremqtt -c "$f" -o /dev/null || exit 1; done; done; done' ;;
    size)     step size $run sh -c 'scripts/size.sh tls12 && scripts/size.sh fwd' ;;
    fuzz)     step fuzz $run sh -c "cmake --preset fuzz >/dev/null && rm -f build/fuzz/tests/fuzz/fuzz_* && cmake --build --preset fuzz && for t in fuzz_local_leg fuzz_rules fuzz_recon fuzz_licence fuzz_reg fuzz_ref fuzz_connack fuzz_health; do echo \$t; done | xargs -P $(nproc) -I T sh -c 'mkdir -p build/fuzz/corpus/T && build/fuzz/tests/fuzz/T -max_total_time=$fuzz_s -timeout=5 -print_final_stats=1 build/fuzz/corpus/T tests/fuzz/corpus/T > build/fuzz/T.log 2>&1; r=\$?; cat build/fuzz/T.log; exit \$r'" ;;
    poc)      step poc $run sh -c 'for d in py c; do RECON_DEVICE=$d python3 -m pytest -p no:cacheprovider -q poc/config-reconciliation || exit 1; done' ;;
    decoder)  step decoder $run sh -c 'python3 -I scripts/log_decode.py tests/log/compact.txt | diff - tests/log/decoded.jsonl && python3 scripts/check_log_contract.py' ;;
    # Several files at once need a folder, a new one each time, so that nothing old is believed.
    cppcheck) step cppcheck $run sh -c 'ours() { python3 -c "import json,sys; json.dump([e for e in json.load(open(sys.argv[1])) if \"/third_party/\" not in e[\"file\"] and \"/build/\" not in e[\"file\"]], open(sys.argv[2], \"w\"))" $1/compile_commands.json $1/ours.json; }; check() { d=$(mktemp -d) && cppcheck --project=$1/ours.json --cppcheck-build-dir=$d -j "$(nproc)" --enable=warning,style,performance,portability --inline-suppr --error-exitcode=1 -q --suppress="*:*third_party/*" --suppress=normalCheckLevelMaxBranches --suppress="constParameterPointer:*tests/unit/fake_pal.c"; }; for p in gcc gcc311; do scripts/build.sh --configure $p >/dev/null && ours build/$p && check build/$p || exit 1; done; scripts/firmware.sh --configure && ours build/fw && check build/fw && python3 scripts/misra/check.py build/gcc build/gcc311 build/fw' ;;
    tidy)     step tidy $run sh -c 'for p in clang clang311; do skip=""; [ $p = clang311 ] && skip="-path src/fwd -prune -o -path tests/fuzz -prune -o -name test_local_leg.c -prune -o -name test_rules.c -prune -o -name test_fwd.c -prune -o -name test_fwd_linux.c -prune -o -name connack_same.c -prune -o -name test_connack_same.c -prune -o"; scripts/build.sh --configure $p >/dev/null && find src tests pal -path tests/size -prune -o -path pal/freertos -prune -o $skip -name "*.c" -print | xargs -P "$(nproc)" -n 4 clang-tidy -p build/$p --quiet || exit 1; done; scripts/firmware.sh --configure && printf "%s\n" pal/freertos/*.c pal/freertos/token/*.c firmware/*.c firmware/bootloader/*.c app/freertos/*.c boards/mps2-an386/*.c | xargs -P "$(nproc)" -n 4 clang-tidy -p build/fw --quiet --checks=-clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling --extra-arg=--target=arm-none-eabi --extra-arg=-isystem/usr/lib/arm-none-eabi/include' ;;
    system)   step system system_tests ;;
    memory)   step memory scripts/memory.sh ;;
    emqx)     step emqx sh -c '"$0" scripts/build.sh gcc gcc311 && scripts/device-tests.sh system gcc IOTC_BROKER=emqx && scripts/device-tests.sh system gcc311 IOTC_BROKER=emqx' $run ;;
    sanitizers) step sanitizers sh -c '"$0" scripts/unit-tests.sh asan asan311 && "$0" scripts/build.sh asan-fwd && scripts/device-tests.sh system asan && scripts/device-tests.sh system asan311 && scripts/device-tests.sh system asan-fwd -k test_forwarder' $run ;;
    hostile)  step hostile sh -c '"$0" scripts/build.sh asan asan311 && for p in asan asan311; do scripts/device-tests.sh system $p IOTC_HOSTILE_SEEDS=$1 IOTC_HOSTILE_SEED_BASE=$2 -k mutated_at_random || exit 1; done' $run "$seeds" "$seed_base" ;;
    tpm)      step tpm sh -c '"$0" scripts/build.sh gcc && scripts/device-tests.sh system gcc IOTC_TOKEN=tpm' $run ;;
    firmware) step firmware sh -c '"$0" scripts/firmware.sh && scripts/device-tests.sh firmware' $run ;;
    linux)    step linux sh -c '"$0" sh -c "scripts/build.sh gcc && scripts/linux-vm.sh" && if [ "$1" = 1 ]; then export IOTC_PARTS="${IOTC_PARTS:-6}"; fi && scripts/device-tests.sh linux_vm' $run "$grouped" ;;
    *) echo "unknown step $s" >&2; exit 2 ;;
    esac
done
wait
}

# In groups, one after another (measured on 4 cores with 8 threads):
# - what is used by many, built once, so that nothing changes under a test;
# - what uses every processor by itself, or is short; the fuzz targets too,
#   as each has a fixed time, and finds less in it on a busy processor;
# - at the same time: what takes long on one processor;
# - at the same time: what mostly waits, for the reference application;
# - one after another, each in parts: the emulated devices, and EMQX. Without
#   the processor when they need it, the board's watchdog resets it, the
#   Linux device goes back to its old system, and EMQX takes over a minute to
#   start: right each time, and a failed test.
builds="" single="" busy="" waiting="" machines=""
for s in $steps; do
    case $s in
    gcc | clang) builds="$builds $s" ;;
    unit | coverage | cppcheck | poc) single="$single $s" ;;
    system | memory | tpm) waiting="$waiting $s" ;;
    firmware | fwlto | linux | emqx) machines="$machines $s" ;;
    api | asyncapi | lto | levels | decoder | size | tidy | fuzz | sanitizers | hostile) busy="$busy $s" ;;
    *) echo "unknown step $s" >&2; exit 2 ;;
    esac
done
# Interrupted: what runs in the background doesn't hear it, nor does a
# container. So the steps, and this repository's containers, are stopped here.
interrupted() {
    trap - INT TERM
    echo "interrupted: stopping" >&2
    # shellcheck disable=SC2086  # numbers
    [ -z "$pids" ] || kill $pids 2>/dev/null || :
    for c in $(podman ps -q --filter volume=/work); do
        [ "$(podman inspect "$c" --format '{{range .Mounts}}{{.Source}}{{end}}' 2>/dev/null)" != "$PWD" ] || podman kill "$c" >/dev/null || :
    done
    exit 130
}
trap interrupted INT TERM
if [ "$grouped" = 1 ]; then
    # shellcheck disable=SC2086  # words
    {
        together=0
        run_steps $builds
        case "$waiting $machines" in *system* | *emqx*) $run scripts/build.sh gcc gcc311 fwd >build/check-builds.log 2>&1 || { echo "FAILED: the builds (build/check-builds.log)"; exit 1; } ;; esac
        run_steps $busy
        together=1
        run_steps $single
        run_steps $waiting
        together=0
        run_steps $machines
    }
else
    # shellcheck disable=SC2086
    run_steps $steps
fi
echo "all in $(($(date +%s) - begun)) s"
failed=$(for f in build/check-*.failed; do [ ! -e "$f" ] || { f=${f#build/check-}; printf ' %s' "${f%.failed}"; }; done)
[ -z "$failed" ] || { echo "failed:$failed"; exit 1; }
