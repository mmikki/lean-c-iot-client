#!/bin/sh
# The steps of scripts/check.sh that a change can affect the most, for
# `scripts/check.sh changed`: what differs from where the branch left
# origin/main, committed or not, and new files. It is a choice, for a quick
# answer while working, not a proof: GitHub runs every step on each pull
# request, and the ones left out are named. A file that no line below knows
# means every default step. On the host:
#   scripts/changed.sh DEFAULT_STEPS          the steps, of these and emqx
#   scripts/changed.sh DEFAULT_STEPS FILE...  the steps for these files
set -eu
cd "$(dirname "$0")/.."
default=$1
shift
if [ $# = 0 ]; then
    base=$(git merge-base "${IOTC_BASE:-origin/main}" HEAD)
    files=$({ git diff --name-only --no-renames "$base"; git ls-files --others --exclude-standard; } | sort -u)
else
    files=$(printf '%s\n' "$@")
fi

code="gcc clang unit coverage cppcheck tidy"
want=""
add() { want="$want $*"; }
while IFS= read -r file; do
    case $file in
    "") ;;
    # Said, not run.
    docs/log-events.*) add decoder ;;
    *.md | LICENSE | docs/* | .gitignore | .github/* | scripts/tour.sh) ;;
    # The contract: the unit tests' examples are made from it, and the PoC's
    # cloud and the system tests read the schemas.
    api/*) add api asyncapi unit poc system ;;
    poc/config-reconciliation/*) add poc system ;;
    poc/*) ;;
    # The client. The parsers have fuzz targets. The firmware's tests run
    # here only for what differs on the device: its TLS, its PAL, its code.
    src/recon/*) add "$code" size system fuzz poc ;;
    src/fwd/*) add "$code" size system fuzz ;;
    src/reg/* | src/cfg_simple/* | src/health/* | src/json/* | src/coremqtt/*) add "$code" size system fuzz ;;
    src/core/* | src/profiles/* | include/*) add "$code" levels size system ;;
    src/tls/* | src/identity/*) add "$code" size system memory tpm firmware ;;
    pal/include/iotc_log_ids.h | pal/common/iotc_log_*) add "$code" decoder levels size system firmware ;;
    pal/linux/*) add "$code" system linux ;;
    pal/freertos/*) add cppcheck tidy firmware ;;
    pal/*) add "$code" size system firmware ;;
    config/*) add "$code" system ;;
    # The applications.
    app/linux/*) add "$code" system linux ;;
    app/site/*) add system ;;
    app/freertos/*) add cppcheck tidy firmware ;;
    app/*) add "$code" system firmware fuzz ;;
    firmware/* | boards/mps2-an386/* | boards/nucleo-c5a3zg/*) add cppcheck tidy firmware ;;
    boards/linux-vm/* | scripts/linux-vm.sh) add linux ;;
    # The tests.
    tests/unit/*) add "$code" ;;
    tests/system/emqx.py) add emqx ;;
    tests/system/*) add system ;;
    tests/firmware/*) add firmware ;;
    tests/linux_vm/*) add linux ;;
    tests/fuzz/*) add tidy fuzz ;;
    tests/size/*) add size ;;
    tests/log/* | scripts/log_decode.py | scripts/check_log_contract.py) add decoder ;;
    scripts/coverage*) add coverage ;;
    scripts/misra/*) add cppcheck ;;
    scripts/size.sh) add size lto ;;
    scripts/memory.sh) add memory ;;
    scripts/firmware.sh) add cppcheck tidy firmware ;;
    scripts/unit-tests.sh) add unit ;;
    # What everything is built with or run by, and what isn't known here.
    *) add "$default" ;;
    esac
done <<EOF
$files
EOF
# clang-tidy reads a header that the build makes.
case " $want " in *" tidy "*) add clang ;; esac
for s in $default emqx; do
    case " $want " in *" $s "*) printf '%s ' "$s" ;; esac
done
