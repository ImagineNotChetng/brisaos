#!/usr/bin/env bash
# Verifies inside QEMU that musl getaddrinfo() resolves via /etc/resolv.conf and /etc/hosts.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/winlinux-test-dns"
TEST_INITRAMFS="$BUILD_DIR/test-dns.cpio.gz"
LOG="$BUILD_DIR/test-dns.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

bash "$PROJECT_ROOT/scripts/uapi-headers.sh"
musl-gcc -static -Wall -Wextra -Werror -O2 -isystem "$BUILD_DIR/uapi" -I"$PROJECT_ROOT/src/net" \
    "$PROJECT_ROOT/tests/test_dns.c" "$PROJECT_ROOT/src/net/nl.c" "$PROJECT_ROOT/src/net/dhcp.c" \
    -o "$BUILD_DIR/test_dns"

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{bin,dev,etc,proc,run,sys}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/test_dns" "$TEST_STAGE/bin/sh"
cp "$PROJECT_ROOT/etc/hosts" "$TEST_STAGE/etc/hosts"
ln -s /run/resolv.conf "$TEST_STAGE/etc/resolv.conf"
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

if grep -qF "[PASS] musl getaddrinfo resolved via /etc/resolv.conf (10.20.30.40)" "$LOG" && \
   grep -qF "[PASS] musl getaddrinfo resolved localhost via /etc/hosts" "$LOG"; then
    echo "[PASS] musl DNS resolution via /etc/resolv.conf verified in QEMU"
else
    echo "[FAIL] DNS test failed (log: $LOG)"
    cat "$LOG"
    exit 1
fi
