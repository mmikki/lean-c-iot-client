#!/bin/sh
# Run a command in the PoC-1 container, with this directory mounted at /work.
#   scripts/podman.sh scripts/build.sh
#   scripts/podman.sh python -m pytest -v
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
image=lean-iotc-poc1
if ! podman image exists "$image"; then
    podman build -t "$image" -f "$here/Containerfile" "$here"
fi
exec podman run --rm -v "$here:/work:Z" -w /work "$image" "$@"
