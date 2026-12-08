#!/bin/sh
# Every check that a change must pass, as CI would run them: the device–cloud
# contract, builds with GCC and Clang at -Werror, the unit tests, and static
# analysis (CODE-1, TEST-1, D-17); the core at every log level and the log
# decoder (LOG-3). Run on the host; it uses the containers.
#   scripts/check.sh            all steps
#   scripts/check.sh unit api   only these
set -eu
cd "$(dirname "$0")/.."
run=scripts/podman.sh
asyncapi_cli=docker.io/asyncapi/cli:6.3.0
steps=${*:-api asyncapi gcc clang unit levels decoder cppcheck tidy}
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
    asyncapi) step asyncapi podman run --rm -v "$PWD/api:/api:Z" -w /api "$asyncapi_cli" validate asyncapi.yaml ;;
    gcc)      step gcc $run sh -c 'cmake --preset gcc && cmake --build --preset gcc' ;;
    clang)    step clang $run sh -c 'cmake --preset clang && cmake --build --preset clang' ;;
    unit)     step unit $run sh -c 'cmake --preset gcc && cmake --build --preset gcc && ctest --preset gcc' ;;
    levels)   step levels $run sh -c 'for l in -1 0 1 2 3; do for f in src/core/*.c; do gcc -std=c99 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wundef -DIOTC_LOG_LEVEL=$l -Iinclude -Ipal/include -Isrc/core -Ithird_party/coremqtt/source/include -Ithird_party/coremqtt/source/interface -Isrc/coremqtt -Ithird_party/backoff/source/include -c "$f" -o /dev/null || exit 1; done; done' ;;
    decoder)  step decoder $run sh -c 'python3 -I scripts/log_decode.py tests/log/compact.txt | diff - tests/log/decoded.jsonl' ;;
    cppcheck) step cppcheck $run sh -c 'cmake --preset gcc >/dev/null && cppcheck --project=build/gcc/compile_commands.json --enable=warning,style,performance,portability --inline-suppr --error-exitcode=1 -q -ithird_party --suppress="*:*third_party/*" --suppress=normalCheckLevelMaxBranches --suppress="constParameterPointer:*tests/unit/fake_pal.c"' ;;
    tidy)     step tidy $run sh -c 'cmake --preset clang >/dev/null && find src tests pal -name "*.c" | xargs clang-tidy -p build/clang --quiet' ;;
    *) echo "unknown step $s" >&2; exit 2 ;;
    esac
done
[ -z "$failed" ] || { echo "failed:$failed"; exit 1; }
