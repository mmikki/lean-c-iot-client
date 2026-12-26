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
# KVM if the machine has it, or several times slower. Each of the two devices'
# tests run in four parts at the same time (scripts/device-tests.sh). Each build and check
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
# Run on the host; it uses the containers.
#   scripts/check.sh            all default steps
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
fuzz_s=${IOTC_FUZZ_SECONDS:-30}   # each target's run
seeds=${IOTC_HOSTILE_SEEDS:-50}   # the step hostile's, for each MQTT version
seed_base=${IOTC_HOSTILE_SEED_BASE:-0}
case "$seeds$seed_base" in *[!0-9]*) echo "IOTC_HOSTILE_SEEDS and IOTC_HOSTILE_SEED_BASE are numbers" >&2; exit 2 ;; esac
scripts/fetch.sh

failed=""
step() { # name command...
    name=$1; shift
    printf '%-9s ' "$name"
    if "$@" >"build/check-$name.log" 2>&1; then echo passed; else echo "FAILED (build/check-$name.log)"; failed="$failed $name"; fi
}
mkdir -p build
for s in $steps; do
    case $s in
    api)      step api $run python3 api/check_api.py --asyncapi-schema /opt/asyncapi/3.0.0-without-id.json ;;
    asyncapi) step asyncapi sh -c 'for f in asyncapi.yaml asyncapi-recon.yaml asyncapi-simple.yaml; do podman run --rm -v "$PWD/api:/api:Z" -w /api "$1" validate "$f" || exit 1; done' sh "$asyncapi_cli" ;;
    gcc)      step gcc $run sh -c 'for p in gcc gcc311 release measure; do cmake --preset $p && cmake --build --preset $p || exit 1; done' ;;
    clang)    step clang $run sh -c 'for p in clang clang311; do cmake --preset $p && cmake --build --preset $p || exit 1; done' ;;
    unit)     step unit $run sh -c 'for p in gcc gcc311; do cmake --preset $p && cmake --build --preset $p && ctest --preset $p || exit 1; done' ;;
    # The storage tests, the longest, link nothing that is optimised at link time.
    lto)      step lto $run sh -c 'cmake --preset lto && cmake --build --preset lto && ctest --preset lto -E "^test_store_lfs" && scripts/size.sh lto' ;;
    fwlto)    step fwlto sh -c '"$0" env IOTC_LTO=1 scripts/firmware.sh && IOTC_FW=build/fw-lto scripts/device-tests.sh firmware' $run ;;
    coverage) step coverage $run sh -c 'cmake --preset cov >/dev/null && cmake --build --preset cov && find build/cov -name "*.gcda" -delete && ctest --preset cov && python3 -I scripts/coverage.py build/cov' ;;
    levels)   step levels $run sh -c 'for v in 0 1; do m=coremqtt; [ $v = 1 ] && m=coremqtt3; for l in -1 0 1 2 3; do for f in src/core/*.c; do gcc -std=c99 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wundef -DIOTC_MQTT_V311=$v -DIOTC_LOG_LEVEL=$l -Iinclude -Ipal/include -Isrc/core -Ithird_party/$m/source/include -Ithird_party/$m/source/interface -Isrc/coremqtt -c "$f" -o /dev/null || exit 1; done; done; done' ;;
    size)     step size $run scripts/size.sh tls12 ;;
    fuzz)     step fuzz $run sh -c "cmake --preset fuzz >/dev/null && cmake --build --preset fuzz && for t in fuzz_local_leg fuzz_rules fuzz_recon fuzz_licence fuzz_reg fuzz_ref fuzz_connack; do mkdir -p build/fuzz/corpus/\$t && build/fuzz/tests/fuzz/\$t -max_total_time=$fuzz_s -timeout=5 -print_final_stats=1 build/fuzz/corpus/\$t tests/fuzz/corpus/\$t || exit 1; done" ;;
    poc)      step poc $run sh -c 'for d in py c; do RECON_DEVICE=$d python3 -m pytest -p no:cacheprovider -q poc/config-reconciliation || exit 1; done' ;;
    decoder)  step decoder $run sh -c 'python3 -I scripts/log_decode.py tests/log/compact.txt | diff - tests/log/decoded.jsonl && python3 scripts/check_log_contract.py' ;;
    cppcheck) step cppcheck $run sh -c 'ours() { python3 -c "import json,sys; json.dump([e for e in json.load(open(sys.argv[1])) if \"/third_party/\" not in e[\"file\"] and \"/build/\" not in e[\"file\"]], open(sys.argv[2], \"w\"))" $1/compile_commands.json $1/ours.json; }; check() { cppcheck --project=$1/ours.json --enable=warning,style,performance,portability --inline-suppr --error-exitcode=1 -q --suppress="*:*third_party/*" --suppress=normalCheckLevelMaxBranches --suppress="constParameterPointer:*tests/unit/fake_pal.c"; }; for p in gcc gcc311; do cmake --preset $p >/dev/null && ours build/$p && check build/$p || exit 1; done; scripts/firmware.sh --configure && ours build/fw && check build/fw' ;;
    tidy)     step tidy $run sh -c 'for p in clang clang311; do skip=""; [ $p = clang311 ] && skip="-path src/fwd -prune -o -path tests/fuzz -prune -o -name test_local_leg.c -prune -o -name test_rules.c -prune -o -name test_fwd.c -prune -o -name test_fwd_linux.c -prune -o -name connack_same.c -prune -o -name test_connack_same.c -prune -o"; cmake --preset $p >/dev/null && find src tests pal -path tests/size -prune -o -path pal/freertos -prune -o $skip -name "*.c" -print | xargs clang-tidy -p build/$p --quiet || exit 1; done; scripts/firmware.sh --configure && clang-tidy -p build/fw --quiet --checks=-clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling --extra-arg=--target=arm-none-eabi --extra-arg=-isystem/usr/lib/arm-none-eabi/include pal/freertos/*.c pal/freertos/token/*.c firmware/*.c firmware/bootloader/*.c app/freertos/*.c boards/mps2-an386/*.c' ;;
    system)   step system $run sh -c 'for p in gcc gcc311; do v=0; [ $p = gcc311 ] && v=1; cmake --preset $p >/dev/null && cmake --build --preset $p >/dev/null && IOTC_REF=build/$p/iotc-ref IOTC_MQTT_V311=$v TTH_JOURNAL=build/system-$p.db python3 -m pytest -p no:cacheprovider -q tests/system || exit 1; done; cmake --preset fwd >/dev/null && cmake --build --preset fwd >/dev/null && IOTC_REF=build/fwd/iotc-ref IOTC_FWD=1 TTH_JOURNAL=build/system-fwd.db python3 -m pytest -p no:cacheprovider -q tests/system/test_forwarder.py' ;;
    memory)   step memory scripts/memory.sh ;;
    emqx)     step emqx $run sh -c 'for p in gcc gcc311; do v=0; [ $p = gcc311 ] && v=1; cmake --preset $p >/dev/null && cmake --build --preset $p >/dev/null && IOTC_REF=build/$p/iotc-ref IOTC_MQTT_V311=$v IOTC_BROKER=emqx TTH_JOURNAL=build/system-emqx-$p.db python3 -m pytest -p no:cacheprovider -q tests/system || exit 1; done' ;;
    sanitizers) step sanitizers $run sh -c 'san=/work/build/san; rm -rf $san && mkdir -p $san; env="ASAN_OPTIONS=log_path=$san/asan:detect_leaks=1 UBSAN_OPTIONS=log_path=$san/ubsan:print_stacktrace=1 IOTC_SANITIZER_LOGS=$san"; for p in asan asan311; do v=0; [ $p = asan311 ] && v=1; cmake --preset $p >/dev/null && cmake --build --preset $p >/dev/null && ctest --preset $p && env $env IOTC_REF=build/$p/iotc-ref IOTC_MQTT_V311=$v TTH_JOURNAL=build/system-$p.db python3 -m pytest -p no:cacheprovider -q tests/system || exit 1; done; cmake --preset asan-fwd >/dev/null && cmake --build --preset asan-fwd >/dev/null && env $env IOTC_REF=build/asan-fwd/iotc-ref IOTC_FWD=1 TTH_JOURNAL=build/system-asan-fwd.db python3 -m pytest -p no:cacheprovider -q tests/system/test_forwarder.py' ;;
    hostile)  step hostile $run sh -c "san=/work/build/san; rm -rf \$san && mkdir -p \$san; env=\"ASAN_OPTIONS=log_path=\$san/asan:detect_leaks=1 UBSAN_OPTIONS=log_path=\$san/ubsan:print_stacktrace=1 IOTC_SANITIZER_LOGS=\$san\"; for p in asan asan311; do v=0; [ \$p = asan311 ] && v=1; cmake --preset \$p >/dev/null && cmake --build --preset \$p >/dev/null && env \$env IOTC_REF=build/\$p/iotc-ref IOTC_MQTT_V311=\$v IOTC_HOSTILE_SEEDS=$seeds IOTC_HOSTILE_SEED_BASE=$seed_base TTH_JOURNAL=build/hostile-\$p.db python3 -m pytest -p no:cacheprovider -q -k random tests/system/test_hostile_server.py || exit 1; done" ;;
    tpm)      step tpm $run sh -c 'cmake --preset gcc >/dev/null && cmake --build --preset gcc >/dev/null && IOTC_REF=build/gcc/iotc-ref IOTC_TOKEN=tpm TTH_JOURNAL=build/system-tpm.db python3 -m pytest -p no:cacheprovider -q tests/system' ;;
    firmware) step firmware sh -c '"$0" scripts/firmware.sh && scripts/device-tests.sh firmware' $run ;;
    linux)    step linux sh -c '"$0" sh -c "cmake --preset gcc >/dev/null && cmake --build --preset gcc >/dev/null && scripts/linux-vm.sh" && scripts/device-tests.sh linux_vm' $run ;;
    *) echo "unknown step $s" >&2; exit 2 ;;
    esac
done
[ -z "$failed" ] || { echo "failed:$failed"; exit 1; }
