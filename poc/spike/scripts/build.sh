#!/bin/sh
# Build the spike's client for Linux, with each Mbed TLS configuration
# (config/default, config/trim, config/trim-restartable). In the container:
#   scripts/podman.sh scripts/build.sh            # all three
#   scripts/podman.sh scripts/build.sh trim       # one
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
for config in ${1:-default trim trim-restartable}; do
    dir=build/linux
    [ "$config" = default ] || dir=build/linux-$config
    cmake -S . -B "$dir" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DSPIKE_CONFIG="$config" >/dev/null
    cmake --build "$dir"
done
