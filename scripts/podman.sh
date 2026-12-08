#!/bin/sh
# Run a command in the build and test container, with the repository
# mounted at /work.
#   scripts/podman.sh cmake --preset gcc
#   scripts/podman.sh python3 api/check_api.py
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
image=lean-iotc-dev
if ! podman image exists "$image" || [ "$here/Containerfile" -nt "$here/.containerfile-built" ]; then
    podman build -t "$image" -f "$here/Containerfile" "$here"
    touch "$here/.containerfile-built"
fi
exec podman run --rm -v "$here:/work:Z" -w /work "$image" "$@"
