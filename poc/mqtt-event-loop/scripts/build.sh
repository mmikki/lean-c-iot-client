#!/bin/sh
# Build poc-mqtt for Linux, and measure the code size of coreMQTT and of the
# connect step for a Cortex-M4 (PoC-2, question 5). Run in the container:
#   scripts/podman.sh scripts/build.sh
set -eu
cd "$(dirname "$0")/.."
scripts/fetch.sh
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel >/dev/null
cmake --build build/linux
scripts/size.sh
