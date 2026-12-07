#!/bin/sh
# Build the spike's client for Linux. In the container:
#   scripts/podman.sh scripts/build.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel >/dev/null
cmake --build build/linux
