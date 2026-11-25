#!/usr/bin/env bash
# Usage: run-qemu.sh [window|serial]
#   window (default): QEMU window; the console is the virtual screen (tty0).
#   serial:           no window; the console is the serial port (ttyS0), attached
#                     to this terminal. Exit QEMU with Ctrl+A then X.
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
MODE="${1:-window}"

case "$MODE" in
    window)
        DISPLAY_ARGS=(-vga virtio)
        CONSOLE="console=tty0"
        ;;
    serial)
        DISPLAY_ARGS=(-nographic)
        CONSOLE="console=ttyS0"
        ;;
    *)
        echo "Usage: $0 [window|serial]" >&2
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
    "${DISPLAY_ARGS[@]}" \
    -append "$CONSOLE"
