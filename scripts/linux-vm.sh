#!/bin/sh
# Build the disk of the Linux device that boards/linux-vm runs in QEMU
# (docs/api-design.md, section 36) into build/linux-vm. In the container,
# after a build of the preset gcc:
#   scripts/podman.sh scripts/linux-vm.sh
# The system is the container image's (/opt/linux-vm); over it go
# boards/linux-vm/rootfs, iotc-ref, and its unit as shipped.
set -eu
cd "$(dirname "$0")/.."
out=build/linux-vm
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
mkdir -p "$out"
cp -a /opt/linux-vm/root/. "$root"
cp -r boards/linux-vm/rootfs/. "$root"
install -m 755 build/gcc/iotc-ref "$root/usr/bin/iotc-ref"
install -m 644 app/linux/iotc-ref.service "$root/etc/systemd/system/iotc-ref.service"
mkdir -p "$root/etc/iotc-ref"
# The group's number is the one the settings' disk uses (tests/linux_vm/conftest.py).
chroot "$root" groupadd -r -g 900 iotc
chroot "$root" useradd -r -u 900 -g iotc -d / -s /usr/sbin/nologin iotc
chroot "$root" systemctl -q enable iotc-ref.service stop-asked.service test-shell.service systemd-networkd.service
chroot "$root" systemctl -q mask serial-getty@ttyS0.service serial-getty@hvc0.service getty@tty1.service
cp "$root"/boot/vmlinuz-* "$out/vmlinuz"
cp "$root"/boot/initrd.img-* "$out/initrd"
rm -f "$out/disk.img"
mke2fs -q -t ext4 -d "$root" "$out/disk.img" 1G
