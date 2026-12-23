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
# IOTC_KVM=1, for the Linux device in QEMU: virtual machines at the
# processor's own speed, where the machine has them. It gives the
# container /dev/kvm, and no more of the host.
if [ "${IOTC_KVM:-0}" = 1 ] && [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    exec podman run --rm --device /dev/kvm -v "$here:/work:Z" -w /work "$image" "$@"
fi
exec podman run --rm -v "$here:/work:Z" -w /work "$image" "$@"
