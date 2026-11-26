#!/usr/bin/env bash
# Verifies that init writes [INIT] messages to /dev/kmsg (kernel log).
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/winlinux-test-kmsg"
TEST_INITRAMFS="$BUILD_DIR/test-kmsg.cpio.gz"
LOG="$BUILD_DIR/test-kmsg.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/tests/test_kmsg.c" -o "$BUILD_DIR/test_kmsg"

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{bin,dev,proc,sys}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/test_kmsg" "$TEST_STAGE/bin/sh"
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

if grep -qF "[PASS] [INIT] messages found in /dev/kmsg" "$LOG"; then
    echo "[PASS] /dev/kmsg logging verified in QEMU"
else
    echo "[FAIL] /dev/kmsg logging test failed (log: $LOG)"
    cat "$LOG"
    exit 1
fi
