#!/usr/bin/env bash
# Verifies that tty1..tty3 and ttyS0 run independent shell sessions with distinct controlling ttys.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/brisa-test-consoles"
TEST_INITRAMFS="$BUILD_DIR/test-consoles.cpio.gz"
LOG="$BUILD_DIR/test-consoles.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/tests/test_consoles.c" -o "$BUILD_DIR/test_consoles"

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{bin,dev,etc/services.d,proc,root,run,sys,tmp}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/bash/bash" "$TEST_STAGE/bin/bash"
cp "$BUILD_DIR/test_consoles" "$TEST_STAGE/bin/test_consoles"
cp "$PROJECT_ROOT/etc/hostname" "$TEST_STAGE/etc/hostname"
cp "$PROJECT_ROOT/etc/services.d/"*.conf "$TEST_STAGE/etc/services.d/"
# Run the verifier on ttyS0 while tty1..tty3 run real /bin/bash sessions.
sed -i 's|^exec=.*|exec=/bin/test_consoles|' "$TEST_STAGE/etc/services.d/ttyS0.conf"
chmod 0755 "$TEST_STAGE/init" "$TEST_STAGE/bin/bash" "$TEST_STAGE/bin/test_consoles"
chmod 0644 "$TEST_STAGE/etc/hostname" "$TEST_STAGE/etc/services.d/"*.conf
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

if grep -qF "[PASS] Independent sessions and ttys verified for tty1..tty3 and ttyS0" "$LOG"; then
    echo "[PASS] Multi-console independent shells verified in QEMU"
else
    echo "[FAIL] Multi-console test failed (log: $LOG)"
    cat "$LOG"
    exit 1
fi
