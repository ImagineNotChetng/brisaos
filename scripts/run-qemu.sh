#!/usr/bin/env bash
# Usage: run-qemu.sh [window|serial|disk|disk-serial]
#   window (default): QEMU window; boots initramfs on tty0.
#   serial:           no window; boots initramfs on serial port (ttyS0).
#   disk:             QEMU window; boots GPT disk image (build/winlinux.img) on tty0.
#   disk-serial:      no window; boots GPT disk image on serial port (ttyS0).
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
MODE="${1:-window}"
DISK_ARGS=()

case "$MODE" in
    window)
        DISPLAY_ARGS=(-vga virtio)
        CONSOLE="console=tty0"
        ;;
    serial)
        DISPLAY_ARGS=(-nographic -vga none)
        CONSOLE="console=ttyS0"
        ;;
    disk)
        DISPLAY_ARGS=(-vga virtio)
        DISK_ARGS=(-drive "file=$BUILD_DIR/winlinux.img,format=raw,if=virtio")
        CONSOLE="console=tty0 root=LABEL=winlinux-root rw"
        ;;
    disk-serial)
        DISPLAY_ARGS=(-nographic -vga none)
        DISK_ARGS=(-drive "file=$BUILD_DIR/winlinux.img,format=raw,if=virtio")
        CONSOLE="console=ttyS0 root=LABEL=winlinux-root rw"
        ;;
    *)
        echo "Usage: $0 [window|serial|disk|disk-serial]" >&2
        exit 1
        ;;
esac

# Use hardware virtualization when available; otherwise fall back to (slower) emulation.
ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
else
    echo "[run-qemu] /dev/kvm not accessible: using software emulation (slower)" >&2
fi

exec qemu-system-x86_64 \
    "${ACCEL_ARGS[@]}" \
    -m 512M \
    -kernel "$BUILD_DIR/bzImage" \
    -initrd "$BUILD_DIR/initramfs.cpio.gz" \
    -netdev user,id=net0 \
    -device virtio-net-pci,netdev=net0 \
    "${DISK_ARGS[@]}" \
    "${DISPLAY_ARGS[@]}" \
    -append "$CONSOLE"
