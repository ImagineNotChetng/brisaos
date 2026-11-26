#!/usr/bin/env bash
# Verifies that PID 1 handles SIGTERM, SIGUSR1, SIGUSR2, and SIGINT as documented.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/winlinux-test-signals"
TEST_INITRAMFS="$BUILD_DIR/test-signals.cpio.gz"
LOG="$BUILD_DIR/test-signals.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/tests/test_signals.c" -o "$BUILD_DIR/test_signals"

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

check_signal() {
    local sig=$1
    local expected_init=$2
    local expected_kernel=$3

    rm -rf "$TEST_STAGE"
    mkdir -p "$TEST_STAGE"/{bin,dev,etc,proc,sys}
    cp "$BUILD_DIR/init" "$TEST_STAGE/init"
    cp "$BUILD_DIR/test_signals" "$TEST_STAGE/bin/sh"
    chmod 0755 "$TEST_STAGE/init" "$TEST_STAGE/bin/sh"
    printf '%s\n' "$sig" > "$TEST_STAGE/etc/test_signal"
    (cd "$TEST_STAGE" && find . -print0 | cpio --null -o --format=newc | gzip -9 > "$TEST_INITRAMFS")

    : > "$LOG"
    timeout "$TIMEOUT" qemu-system-x86_64 \
        "${ACCEL_ARGS[@]}" \
        -m 512M \
        -no-reboot \
        -kernel "$BUILD_DIR/bzImage" \
        -initrd "$TEST_INITRAMFS" \
        -nographic \
        -append "console=ttyS0" > "$LOG" 2>&1 || true

    if grep -qF "$expected_init" "$LOG" && grep -qF "$expected_kernel" "$LOG"; then
        echo "[PASS] $sig -> $expected_init"
    else
        echo "[FAIL] Signal $sig failed (log: $LOG)"
        cat "$LOG"
        exit 1
    fi
}

check_signal "SIGTERM" "[INIT] Received SIGTERM: powering off..." "reboot: Power down"
check_signal "SIGUSR1" "[INIT] Received SIGUSR1: powering off..." "reboot: Power down"
check_signal "SIGUSR2" "[INIT] Received SIGUSR2: rebooting..." "reboot: Restarting system"
check_signal "SIGINT"  "[INIT] Received SIGINT (Ctrl+Alt+Del): rebooting..." "reboot: Restarting system"
