#!/usr/bin/env bash
# Verifies clean shutdown sequence: SIGTERM, SIGKILL escalation, reverse unmount, poweroff.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/winlinux-test-shutdown"
TEST_INITRAMFS="$BUILD_DIR/test-shutdown.cpio.gz"
LOG="$BUILD_DIR/test-shutdown.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/tests/test_shutdown.c" -o "$BUILD_DIR/test_shutdown"

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{bin,dev,proc,sys}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/test_shutdown" "$TEST_STAGE/bin/sh"
chmod 0755 "$TEST_STAGE/init" "$TEST_STAGE/bin/sh"
(cd "$TEST_STAGE" && find . -print0 | cpio --null -o --format=newc | gzip -9 > "$TEST_INITRAMFS")

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"
timeout "$TIMEOUT" qemu-system-x86_64 \
    "${ACCEL_ARGS[@]}" \
    -m 512M \
    -kernel "$BUILD_DIR/bzImage" \
    -initrd "$TEST_INITRAMFS" \
    -nographic \
    -append "console=ttyS0" > "$LOG" 2>&1 || true

if grep -qF "[INIT] Sending SIGTERM to all processes..." "$LOG" && \
   grep -qF "[INIT] Sending SIGKILL to remaining processes..." "$LOG" && \
   grep -qF "[INIT] Unmounted /sys" "$LOG" && \
   grep -qF "[INIT] Unmounted /proc" "$LOG" && \
   grep -qF "reboot: Power down" "$LOG"; then
    echo "[PASS] Clean shutdown sequence (SIGTERM -> SIGKILL -> unmount) verified in QEMU"
else
    echo "[FAIL] Clean shutdown test failed (log: $LOG)"
    cat "$LOG"
    exit 1
fi
