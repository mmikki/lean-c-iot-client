#!/bin/sh
# Run a command in the spike's container, with this directory mounted at /work.
#   scripts/podman.sh scripts/build.sh
#   scripts/podman.sh python -m pytest -v tests
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
image=lean-iotc-spike
if ! podman image exists "$image"; then
    podman build -t "$image" -f "$here/Containerfile" "$here"
fi
exec podman run --rm -v "$here:/work:Z" -w /work "$image" "$@"
