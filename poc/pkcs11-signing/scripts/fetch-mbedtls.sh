#!/bin/sh
# Fetch the pinned Mbed TLS releases into third_party/, and apply PoC-1's
# driver patches. Safe to run again.
set -eu
cd "$(dirname "$0")/.."
mkdir -p third_party

fetch() { # tag dir
    if [ ! -d "third_party/$2" ]; then
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$1" \
            --recurse-submodules --shallow-submodules \
            https://github.com/Mbed-TLS/mbedtls.git "third_party/$2"
    fi
}

patch_tree() { # dir patch
    if git -C "$1" apply --reverse --check "$2" 2>/dev/null; then
        echo "$1: patch already applied"
    else
        git -C "$1" apply "$2"
        echo "$1: patch applied"
    fi
}

fetch v3.6.8 mbedtls-3.6
fetch v4.3.0 mbedtls-4
fetch v4.1.2 mbedtls-4.1   # the 4.x LTS, supported until March 2029
patch_tree third_party/mbedtls-3.6 "$PWD/patches/mbedtls-3.6.8.patch"
patch_tree third_party/mbedtls-4/tf-psa-crypto "$PWD/patches/tf-psa-crypto-mbedtls-4.3.0.patch"
patch_tree third_party/mbedtls-4.1/tf-psa-crypto "$PWD/patches/tf-psa-crypto-mbedtls-4.1.2.patch"

# Mbed TLS 3.6 keeps its generated dispatch layer in the source tree, so it
# is regenerated here. Mbed TLS 4 generates it during the build.
(cd third_party/mbedtls-3.6 && python3 scripts/generate_driver_wrappers.py)
