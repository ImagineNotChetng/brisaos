#!/usr/bin/env bash
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"

exec qemu-system-x86_64 \
    -enable-kvm \
    -m 512M \
    -kernel "$BUILD_DIR/bzImage" \
    -initrd "$BUILD_DIR/initramfs.cpio.gz" \
    -vga virtio \
    -append "console=tty0"