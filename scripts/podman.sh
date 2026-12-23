#!/bin/sh
# Run a command in the build and test container, with the repository
# mounted at /work.
#   scripts/podman.sh cmake --preset gcc
#   scripts/podman.sh python3 api/check_api.py
#   scripts/podman.sh --image     only build the image if needed, and say its name
# The image is named after its Containerfile's contents, so worktrees with
# different ones don't replace each other's, and one that changes is built
# anew. Old ones stay: `podman images lean-iotc-dev` lists them, and
# `podman rmi lean-iotc-dev:TAG` removes one.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
hash=$(sha256sum <"$here/Containerfile" | cut -c1-12)
image=localhost/lean-iotc-dev:$hash
if ! podman image exists "$image"; then
    podman build -t "$image" -f "$here/Containerfile" "$here" >&2
fi
if [ "${1:-}" = --image ]; then
    echo "$image"
    exit
fi
# IOTC_KVM=1, for the Linux device in QEMU: virtual machines at the
# processor's own speed, where the machine has them. It gives the
# container /dev/kvm, and no more of the host.
if [ "${IOTC_KVM:-0}" = 1 ] && [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    exec podman run --rm --device /dev/kvm -v "$here:/work:Z" -w /work "$image" "$@"
fi
exec podman run --rm -v "$here:/work:Z" -w /work "$image" "$@"
