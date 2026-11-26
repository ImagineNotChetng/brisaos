#!/usr/bin/env bash
# Verifies that PID 1 reaps reparented orphans so no 'Z' processes remain in /proc/*/stat.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/winlinux-test-orphan"
TEST_INITRAMFS="$BUILD_DIR/test-orphan.cpio.gz"
LOG="$BUILD_DIR/test-orphan.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/tests/test_orphan_reap.c" -o "$BUILD_DIR/test_orphan_reap"

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{bin,dev,proc,sys}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/test_orphan_reap" "$TEST_STAGE/bin/sh"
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

if grep -q "\[PASS\] No zombie processes in /proc/\*/stat" "$LOG" && \
   grep -q "\[INIT\] Reaped orphan child PID" "$LOG"; then
    echo "[PASS] Orphan reaping verified in QEMU"
else
    echo "[FAIL] Orphan reaping test failed (log: $LOG)"
    cat "$LOG"
    exit 1
fi
