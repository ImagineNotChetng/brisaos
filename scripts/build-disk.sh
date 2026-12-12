#!/usr/bin/env bash
# Populates rootfs/ following BrisaOS's FHS layout and builds build/brisa.img:
#   Partition 1: EFI System Partition (FAT32, 32 MiB)
#   Partition 2: Root filesystem (ext4, label=brisa-root, ~94 MiB)
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
ROOTFS_DIR="$PROJECT_ROOT/rootfs"
DISK_IMG="$BUILD_DIR/brisa.img"

DISK_SIZE_MIB=128
ESP_START_SEC=2048
ESP_SIZE_SEC=65536      # 32 MiB
ROOT_START_SEC=67584    # 33 MiB
ROOT_SIZE_SEC=192512    # 94 MiB (leaves 1 MiB at end for backup GPT)

ROOT_LABEL="brisa-root"
ROOT_UUID="49a8d8e6-7c3b-4d21-9b1f-100000000001"

UTILS=(
    ls cat echo env mkdir rmdir rm cp mv touch ln chmod
    head tail grep wc ps kill free uptime df du mount umount
    dmesg uname date sleep clear lsmod lsinput loadkeys ip nslookup ping notify-send
)
SBIN_UTILS=(modprobe reboot poweroff)

if [ ! -x "$BUILD_DIR/init" ] || [ ! -x "$BUILD_DIR/bash/bash" ] || [ ! -x "$BUILD_DIR/devd" ] || [ ! -x "$BUILD_DIR/dhcpc" ] || [ ! -x "$BUILD_DIR/netd" ] || [ ! -x "$BUILD_DIR/netctl" ] || [ ! -x "$BUILD_DIR/fwctl" ] || [ ! -x "$BUILD_DIR/fetch" ] || [ ! -x "$BUILD_DIR/drmtest" ] || [ ! -x "$BUILD_DIR/inputtest" ] || [ ! -x "$BUILD_DIR/gfxdemo" ] || [ ! -x "$BUILD_DIR/compositor" ] || [ ! -x "$BUILD_DIR/havoc" ] || [ ! -x "$BUILD_DIR/ui-gallery" ] || [ ! -x "$BUILD_DIR/desktop-shell" ]; then
    echo "[ERR] Binaries missing in $BUILD_DIR; run 'make' first." >&2
    exit 1
fi

echo "[1/4] Populating rootfs/..."
rm -rf "$ROOTFS_DIR"
mkdir -p "$ROOTFS_DIR"/{bin,boot/efi,dev,etc/services.d,home,lib,media,mnt,proc,root,run,sbin,sys,tmp,usr,var/log,var/tmp}
chmod 0700 "$ROOTFS_DIR/root"
chmod 1777 "$ROOTFS_DIR/tmp" "$ROOTFS_DIR/var/tmp"
ln -s ../bin "$ROOTFS_DIR/usr/bin"
ln -s ../sbin "$ROOTFS_DIR/usr/sbin"
ln -s ../lib "$ROOTFS_DIR/usr/lib"
MUSL_LIBC="/usr/lib/x86_64-linux-musl/libc.so"
if [ ! -f "$MUSL_LIBC" ]; then
    MUSL_LIBC="/lib/ld-musl-x86_64.so.1"
fi
cp -L "$MUSL_LIBC" "$ROOTFS_DIR/lib/ld-musl-x86_64.so.1"
chmod 0755 "$ROOTFS_DIR/lib/ld-musl-x86_64.so.1"
ln -s ld-musl-x86_64.so.1 "$ROOTFS_DIR/lib/libc.so"
cp -a "$BUILD_DIR/mesa/lib"/libz.so* "$BUILD_DIR/mesa/lib"/libdrm.so* \
    "$BUILD_DIR/mesa/lib"/libgbm.so* "$BUILD_DIR/mesa/lib"/libEGL.so* \
    "$BUILD_DIR/mesa/lib"/libGLESv2.so* "$BUILD_DIR/mesa/lib"/libgallium-*.so \
    "$BUILD_DIR/mesa/lib/gbm" "$ROOTFS_DIR/lib/"

cp "$BUILD_DIR/init" "$ROOTFS_DIR/sbin/init"
chmod 0755 "$ROOTFS_DIR/sbin/init"
ln -s sbin/init "$ROOTFS_DIR/init"

cp "$BUILD_DIR/devd" "$ROOTFS_DIR/sbin/devd"
chmod 0755 "$ROOTFS_DIR/sbin/devd"
cp "$BUILD_DIR/dhcpc" "$ROOTFS_DIR/sbin/dhcpc"
chmod 0755 "$ROOTFS_DIR/sbin/dhcpc"
cp "$BUILD_DIR/netd" "$ROOTFS_DIR/sbin/netd"
chmod 0755 "$ROOTFS_DIR/sbin/netd"
cp "$BUILD_DIR/fwctl" "$ROOTFS_DIR/sbin/fwctl"
chmod 0755 "$ROOTFS_DIR/sbin/fwctl"

cp /sbin/e2fsck.static "$ROOTFS_DIR/sbin/e2fsck"
chmod 0755 "$ROOTFS_DIR/sbin/e2fsck"
ln -s e2fsck "$ROOTFS_DIR/sbin/fsck.ext4"
ln -s /proc/mounts "$ROOTFS_DIR/etc/mtab"
ln -s /run/resolv.conf "$ROOTFS_DIR/etc/resolv.conf"

cp "$BUILD_DIR/bash/bash" "$ROOTFS_DIR/bin/bash"
chmod 0755 "$ROOTFS_DIR/bin/bash"
ln -s bash "$ROOTFS_DIR/bin/sh"

for util in "${UTILS[@]}" fetch netctl drmtest inputtest gfxdemo compositor havoc ui-gallery desktop-shell; do
    cp "$BUILD_DIR/$util" "$ROOTFS_DIR/bin/$util"
    chmod 0755 "$ROOTFS_DIR/bin/$util"
done
for util in "${SBIN_UTILS[@]}"; do
    cp "$BUILD_DIR/$util" "$ROOTFS_DIR/sbin/$util"
    chmod 0755 "$ROOTFS_DIR/sbin/$util"
done

cp "$PROJECT_ROOT/etc/hostname" "$ROOTFS_DIR/etc/hostname"
cp "$PROJECT_ROOT/etc/hosts" "$ROOTFS_DIR/etc/hosts"
cp "$PROJECT_ROOT/etc/fstab" "$ROOTFS_DIR/etc/fstab"
cp "$PROJECT_ROOT/etc/devd.rules" "$ROOTFS_DIR/etc/devd.rules"
cp "$PROJECT_ROOT/etc/bash.bashrc" "$ROOTFS_DIR/etc/bash.bashrc"
chmod 0644 "$ROOTFS_DIR/etc/bash.bashrc"
mkdir -p "$ROOTFS_DIR/usr/share/licenses/bash"
cp "$BUILD_DIR/bash/COPYING" "$ROOTFS_DIR/usr/share/licenses/bash/COPYING"
chmod 0644 "$ROOTFS_DIR/usr/share/licenses/bash/COPYING"
bash "$PROJECT_ROOT/scripts/install-zoneinfo.sh" "$ROOTFS_DIR"
if [ -f /etc/ssl/certs/ca-certificates.crt ]; then
    mkdir -p "$ROOTFS_DIR/etc/ssl/certs"
    cp /etc/ssl/certs/ca-certificates.crt "$ROOTFS_DIR/etc/ssl/certs/ca-certificates.crt"
    chmod 0644 "$ROOTFS_DIR/etc/ssl/certs/ca-certificates.crt"
fi
mkdir -p "$ROOTFS_DIR/usr/share/keymaps"
cp "$PROJECT_ROOT/share/keymaps/"*.map "$ROOTFS_DIR/usr/share/keymaps/"
cp "$PROJECT_ROOT/etc/keymap" "$ROOTFS_DIR/etc/keymap"
chmod 0644 "$ROOTFS_DIR/usr/share/keymaps/"*.map "$ROOTFS_DIR/etc/keymap"
mkdir -p "$ROOTFS_DIR/usr/share/fonts"
cp "$BUILD_DIR/fonts/"* "$ROOTFS_DIR/usr/share/fonts/"
chmod 0644 "$ROOTFS_DIR/usr/share/fonts/"*
mkdir -p "$ROOTFS_DIR/usr/share/icons"
cp "$PROJECT_ROOT/share/icons/"*.svg "$PROJECT_ROOT/share/icons/LICENSE.txt" "$ROOTFS_DIR/usr/share/icons/"
chmod 0644 "$ROOTFS_DIR/usr/share/icons/"*
mkdir -p "$ROOTFS_DIR/usr/share/locale"
cp "$PROJECT_ROOT/share/locale/"*.lang "$ROOTFS_DIR/usr/share/locale/"
chmod 0644 "$ROOTFS_DIR/usr/share/locale/"*
mkdir -p "$ROOTFS_DIR/usr/share/wallpapers"
cp "$PROJECT_ROOT/share/wallpapers/"*.svg "$PROJECT_ROOT/share/wallpapers/LICENSE.txt" "$ROOTFS_DIR/usr/share/wallpapers/"
chmod 0644 "$ROOTFS_DIR/usr/share/wallpapers/"*
mkdir -p "$ROOTFS_DIR/usr/share/apps"
cp "$PROJECT_ROOT/share/apps/"*.app "$ROOTFS_DIR/usr/share/apps/"
chmod 0644 "$ROOTFS_DIR/usr/share/apps/"*
bash "$PROJECT_ROOT/scripts/build-apps.sh" install "$ROOTFS_DIR"
# Kernel modules: the tree plus the text indexes modprobe reads (built by `make kernel`).
if [ -d "$BUILD_DIR/modules" ]; then
    for kdir in "$BUILD_DIR/modules"/*; do
        release="$(basename "$kdir")"
        mkdir -p "$ROOTFS_DIR/lib/modules/$release"
        cp -r "$kdir/kernel" "$ROOTFS_DIR/lib/modules/$release/"
        cp "$kdir/modules.dep" "$kdir/modules.alias" "$kdir/modules.builtin" "$ROOTFS_DIR/lib/modules/$release/"
    done
else
    echo "[WARN] $BUILD_DIR/modules missing: run 'make kernel' to include kernel modules" >&2
fi

cp "$PROJECT_ROOT/etc/services.d/"*.conf "$ROOTFS_DIR/etc/services.d/"
chmod 0644 "$ROOTFS_DIR/etc/hostname" "$ROOTFS_DIR/etc/hosts" "$ROOTFS_DIR/etc/fstab" "$ROOTFS_DIR/etc/devd.rules" "$ROOTFS_DIR/etc/services.d/"*.conf

if [ -f "$BUILD_DIR/bzImage" ]; then
    cp "$BUILD_DIR/bzImage" "$ROOTFS_DIR/boot/bzImage"
    chmod 0644 "$ROOTFS_DIR/boot/bzImage"
fi

TMP_WORK="$(mktemp -d)"
trap 'rm -rf "$TMP_WORK"' EXIT
ESP_IMG="$TMP_WORK/esp.img"
ROOT_IMG="$TMP_WORK/root.img"

echo "[2/4] Creating GPT partition table..."
rm -f "$DISK_IMG"
truncate -s "${DISK_SIZE_MIB}M" "$DISK_IMG"
sfdisk -q "$DISK_IMG" <<EOF
label: gpt
unit: sectors
first-lba: 2048

start=${ESP_START_SEC}, size=${ESP_SIZE_SEC}, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name="EFI"
start=${ROOT_START_SEC}, size=${ROOT_SIZE_SEC}, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4, name="${ROOT_LABEL}"
EOF

echo "[3/4] Formatting EFI System Partition (FAT32)..."
truncate -s "$((ESP_SIZE_SEC * 512))" "$ESP_IMG"
/sbin/mkfs.vfat -F 32 -n "BRISAEFI" "$ESP_IMG" >/dev/null
dd if="$ESP_IMG" of="$DISK_IMG" bs=512 seek="$ESP_START_SEC" conv=notrunc status=none

echo "[4/4] Formatting root partition (ext4) from rootfs/..."
truncate -s "$((ROOT_SIZE_SEC * 512))" "$ROOT_IMG"
/sbin/mkfs.ext4 -q -F -L "$ROOT_LABEL" -U "$ROOT_UUID" -d "$ROOTFS_DIR" "$ROOT_IMG"
dd if="$ROOT_IMG" of="$DISK_IMG" bs=512 seek="$ROOT_START_SEC" conv=notrunc status=none

echo "Done! Created: $DISK_IMG (${DISK_SIZE_MIB} MiB GPT: EFI + ext4 '$ROOT_LABEL')"
