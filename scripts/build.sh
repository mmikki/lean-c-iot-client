#!/bin/sh
# Configure and build presets. In the container:
#   scripts/podman.sh scripts/build.sh gcc gcc311
#   scripts/podman.sh scripts/build.sh --configure gcc     only configure
# The build time in the client (TLS-8, CMakeLists.txt) is the start of the
# day, unless SOURCE_DATE_EPOCH is set: with the time of each run, there would
# always be something to build again. One at a time for each preset, as
# scripts/check.sh runs steps at the same time.
set -eu
cd "$(dirname "$0")/.."
export SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(($(date +%s) / 86400 * 86400))}"
build='cmake --preset "$1" && cmake --build --preset "$1"'
[ "$1" != --configure ] || { shift; build='cmake --preset "$1"'; }
mkdir -p build
for p in "$@"; do
    flock "build/.lock-$p" sh -c "$build" sh "$p"
done
