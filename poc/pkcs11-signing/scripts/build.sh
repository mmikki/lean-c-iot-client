#!/bin/sh
# Build poc-client against Mbed TLS 3.6, 4.1 LTS and 4.x. Run in the container:
#   scripts/podman.sh scripts/build.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch-mbedtls.sh
# build/<version>: as in production. build/<version>-mt: with Mbed TLS's
# mutexes (MBEDTLS_THREADING_C), for the R-9 tests.
for v in 3.6 4.1 4; do
    for mt in OFF ON; do
        dir="build/$v"
        [ "$mt" = ON ] && dir="build/$v-mt"
        cmake -S . -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
            -DMBEDTLS_DIR="third_party/mbedtls-$v" -DPOC_THREADING="$mt" >/dev/null
        cmake --build "$dir"
    done
done
