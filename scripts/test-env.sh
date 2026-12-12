#!/usr/bin/env bash
# Verifies that init sets hostname from /etc/hostname and exports PATH, HOME, TERM,
# SHELL, LC_CTYPE and XDG_RUNTIME_DIR.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/brisa-test-env"
TEST_INITRAMFS="$BUILD_DIR/test-env.cpio.gz"
LOG="$BUILD_DIR/test-env.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/tests/test_env.c" -o "$BUILD_DIR/test_env"

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{bin,dev,etc,proc,root,sys}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/test_env" "$TEST_STAGE/bin/sh"
cp "$PROJECT_ROOT/etc/hostname" "$TEST_STAGE/etc/hostname"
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

if grep -qF "[PASS] Hostname and child environment verified" "$LOG"; then
    echo "[PASS] Hostname and child environment verified in QEMU"
else
    echo "[FAIL] Hostname/environment test failed (log: $LOG)"
    cat "$LOG"
    exit 1
fi
