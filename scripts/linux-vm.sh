#!/bin/sh
# Build the disk of the Linux device that boards/linux-vm runs in QEMU
# (docs/api-design.md, sections 36 and 38), and the updates that its tests
# offer it, into build/linux-vm. In the container, after a build of the
# preset gcc:
#   scripts/podman.sh scripts/linux-vm.sh
# The system is the container image's (/opt/linux-vm); over it go
# boards/linux-vm/rootfs, iotc-ref, iotc-update, iotc-monitor, and their units as shipped.
# The disk has the boot loader's partition, two for the system, of which the
# second is empty, one for data, and a small one for the updates' records.
#
# The keys are made here, at each build, and are worth nothing: the
# repository holds none.
set -eu
cd "$(dirname "$0")/.."
out=$PWD/build/linux-vm
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
rm -rf "$out"
mkdir -p "$out/updates" "$out/server"
esp=64 system=700 data=128 update=16   # MiB

# --- Keys: the maker's, someone else's, and the update server's ---------------------

keys=$work/keys
mkdir "$keys"
authority() { # name
    openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj "/CN=$1" -days 36500 \
        -keyout "$keys/$1.key" -out "$keys/$1.pem" 2>/dev/null
}
certificate() { # name, its authority, extension, x509's options for its dates
    name=$1 ca=$2 ext=$3
    shift 3
    openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -subj "/CN=$name" \
        -keyout "$keys/$name.key" -out "$work/$name.csr" 2>/dev/null
    printf '%s\n' "$ext" "basicConstraints=critical,CA:false" "subjectKeyIdentifier=hash" \
        "authorityKeyIdentifier=keyid" > "$work/ext"
    openssl x509 -req -in "$work/$name.csr" -CA "$keys/$ca.pem" -CAkey "$keys/$ca.key" -extfile "$work/ext" \
        -out "$keys/$name.pem" "$@" 2>/dev/null
}
authority maker
authority stranger
authority server-ca
signing="extendedKeyUsage=codeSigning"
certificate signer maker "$signing" -days 36500
certificate stranger-signer stranger "$signing" -days 36500
certificate expired-signer maker "$signing" -not_before 20200101000000Z -not_after 20210101000000Z
certificate updates.test server-ca "subjectAltName=DNS:updates.test" -days 365
cp "$keys/updates.test.key" "$keys/updates.test.pem" "$out/server/"

# --- The system --------------------------------------------------------------------

root=$work/root
mkdir "$root"
cp -a /opt/linux-vm/root/. "$root"
cp -r boards/linux-vm/rootfs/. "$root"
install -m 755 build/gcc/iotc-update build/gcc/iotc-monitor "$root/usr/bin/"
install -m 644 app/linux/iotc-monitor.conf "$root/etc/"
install -m 644 app/linux/iotc-ref.service app/linux/iotc-update.service app/linux/iotc-update.socket \
    app/linux/iotc-monitor.service app/linux/iotc-monitor.timer \
    "$root/etc/systemd/system/"
cp "$keys/maker.pem" "$keys/server-ca.pem" "$root/etc/rauc/"
# The group's number is the one the settings' disk uses (tests/linux_vm/conftest.py).
chroot "$root" groupadd -r -g 900 iotc
chroot "$root" useradd -r -u 900 -g iotc -d / -s /usr/sbin/nologin iotc
# /dev/tpmrm0 is the group tss's.
chroot "$root" usermod -aG tss iotc
chroot "$root" systemctl -q enable iotc-ref.service iotc-update.service iotc-update.socket stop-asked.service \
    test-shell.service test-monitor.service systemd-networkd.service
chroot "$root" systemctl -q mask serial-getty@ttyS0.service serial-getty@hvc0.service getty@tty1.service
# They would write into the system's own partition, which is read-only. Nobody
# logs in.
chroot "$root" systemctl -q mask systemd-networkd-persistent-storage.service systemd-random-seed.service \
    systemd-logind.service
# The places that others are mounted on, as the running system can't make them.
mkdir -p "$root/etc/iotc-ref" "$root/data" "$root/efi" "$root/update" "$root/var/lib/iotc-ref"
chroot "$root" chown iotc:iotc /var/lib/iotc-ref
# systemd sets a clock that is behind this file's date to it: a device that has lost
# its time takes the system's, as the client does (TLS-8).
touch "$root/usr/lib/clock-epoch"
# Empty: systemd then makes an ID in memory, at each start.
: > "$root/etc/machine-id"
ln "$root"/boot/vmlinuz-* "$root/vmlinuz.new" && mv -f "$root/vmlinuz.new" "$root/vmlinuz"
ln "$root"/boot/initrd.img-* "$root/initrd.new" && mv -f "$root/initrd.new" "$root/initrd.img"

system_image() { # its version, iotc-ref's file, the oldest version it allows
    install -m 755 "$2" "$root/usr/bin/iotc-ref"
    sed -e "s|^version=.*|version=$1|" -e "s|^url=.*|url=https://updates.test:8443|" -e "s|^trial_s=.*|trial_s=30|" \
        -e "s|^install_s=.*|install_s=120|" app/linux/iotc-update.conf > "$root/etc/iotc-update.conf"
    sed "s|^min-bundle-version=.*|min-bundle-version=$3|" boards/linux-vm/rootfs/etc/rauc/system.conf \
        > "$root/etc/rauc/system.conf"
    mke2fs -q -t ext4 -d "$root" "$work/system-$1" ${system}M
}
bundle() { # file, version, image, signer, model
    mkdir "$work/bundle"
    ln "$3" "$work/bundle/system.img"
    printf '%s\n' "[update]" "compatible=$5" "version=$2" "[bundle]" "format=verity" \
        "[image.rootfs]" "filename=system.img" > "$work/bundle/manifest.raucm"
    rauc bundle --cert="$keys/$4.pem" --key="$keys/$4.key" --mksquashfs-args="-comp zstd -Xcompression-level 1" \
        "$work/bundle" "$out/updates/$1.raucb" > "$work/log" 2>&1 || { cat "$work/log"; exit 1; }
    rm -r "$work/bundle"
}

system_image 1.0.0 build/gcc/iotc-ref 1.0.0
system_image 1.1.0 build/gcc/iotc-ref-next 1.0.0
# A security fix: once it is confirmed, the version before never starts again.
system_image 1.2.0 build/gcc/iotc-ref-next 1.2.0
# Signed, but it can't connect.
system_image 1.3.0 /bin/false 1.0.0
dd if=/dev/urandom of="$work/small" bs=1M count=1 status=none

model=iotc-ref-linux-vm
for v in 1.1.0 1.2.0 1.3.0; do
    bundle "$v" "$v" "$work/system-$v" signer $model
done
# Turned down before anything of the image is used, so a small one will do.
bundle 1.4.0 1.9.0 "$work/small" signer $model              # another version than its name's
bundle 1.4.1 1.4.1 "$work/small" stranger-signer $model
bundle 1.4.2 1.4.2 "$work/small" expired-signer $model
bundle 1.4.3 1.4.3 "$work/small" signer another-model
bundle 0.9.0 0.9.0 "$work/small" signer $model              # too old

# --- The disk ----------------------------------------------------------------------

mkdir -p "$work/data/iotc-ref"
chown 900:900 "$work/data/iotc-ref"
chmod 700 "$work/data/iotc-ref"
mke2fs -q -t ext4 -d "$work/data" "$work/data.img" ${data}M

# What a factory records of the system it installs, as RAUC does.
mkdir -p "$work/update/rauc"
printf '%s\n' "[slot.rootfs.0]" "bundle.version=1.0.0" "status=ok" "size=$((system * 1048576))" \
    "sha256=$(sha256sum < "$work/system-1.0.0" | cut -d' ' -f1)" > "$work/update/rauc/central.raucs"
mke2fs -q -t ext4 -d "$work/update" "$work/update.img" ${update}M

cat > "$work/early.cfg" <<'EOF'
search --no-floppy --set=root --label ESP
configfile ($root)/grub.cfg
# Not found: never GRUB's prompt.
sleep 5
reboot
EOF
grub-mkimage -O x86_64-efi -o "$work/BOOTX64.EFI" -p / -c "$work/early.cfg" \
    part_gpt fat ext2 normal configfile search search_label linux loadenv test regexp echo serial terminal boot sleep reboot
grub-editenv "$work/grubenv" create
grub-editenv "$work/grubenv" set ORDER="A B" A_OK=1 A_TRY=0 B_OK=0 B_TRY=0
truncate -s ${esp}M "$work/esp"
mkfs.vfat -n ESP "$work/esp" >/dev/null
mmd -i "$work/esp" ::/EFI ::/EFI/BOOT
mcopy -i "$work/esp" "$work/BOOTX64.EFI" ::/EFI/BOOT/BOOTX64.EFI
mcopy -i "$work/esp" boards/linux-vm/grub.cfg "$work/grubenv" ::/

truncate -s $((1 + esp + 2 * system + data + update + 1))M "$out/disk.img"
sfdisk -q "$out/disk.img" <<EOF
label: gpt
start=1MiB, size=${esp}MiB, type=uefi, name=esp
size=${system}MiB, type=linux, name=system-a
size=${system}MiB, type=linux, name=system-b
size=${data}MiB, type=linux, name=data
size=${update}MiB, type=linux, name=update
EOF
at=1
for part in "$work/esp:$esp" "$work/system-1.0.0:$system" ":$system" "$work/data.img:$data" "$work/update.img:$update"; do
    [ -z "${part%%:*}" ] || dd if="${part%%:*}" of="$out/disk.img" bs=1M seek=$at conv=notrunc,sparse status=none
    at=$((at + ${part##*:}))
done
cp /usr/share/OVMF/OVMF_CODE_4M.fd "$out/uefi-code.fd"
cp /usr/share/OVMF/OVMF_VARS_4M.fd "$out/uefi-vars.fd"
