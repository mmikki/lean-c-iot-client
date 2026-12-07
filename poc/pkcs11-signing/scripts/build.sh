#!/bin/sh
# Build poc-client against Mbed TLS 3.6 and 4.x. Run in the container:
#   scripts/podman.sh scripts/build.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch-mbedtls.sh
for v in 3.6 4; do
    cmake -S . -B "build/$v" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
        -DMBEDTLS_DIR="third_party/mbedtls-$v" >/dev/null
    cmake --build "build/$v"
done
