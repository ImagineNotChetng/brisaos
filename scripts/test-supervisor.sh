#!/usr/bin/env bash
# Verifies that killing a supervised service restarts it with backoff and stops it on shutdown.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/winlinux-test-supervisor"
TEST_INITRAMFS="$BUILD_DIR/test-supervisor.cpio.gz"
LOG="$BUILD_DIR/test-supervisor.log"
TIMEOUT=120

cleanup() {
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS"
}
trap cleanup EXIT

musl-gcc -static -Wall -Wextra -Werror -O2 "$PROJECT_ROOT/tests/test_supervisor.c" -o "$BUILD_DIR/test_supervisor"
musl-gcc -static -Wall -Wextra -Werror -O2 -x c - -o "$BUILD_DIR/test_worker" << 'EOF'
#include <unistd.h>
int main(void) {
    while (1) {
        sleep(30);
    }
    return 0;
}
EOF

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{bin,dev,etc/services.d,proc,run,sys,tmp}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/test_supervisor" "$TEST_STAGE/bin/controller"
cp "$BUILD_DIR/test_worker" "$TEST_STAGE/bin/worker"
chmod 0755 "$TEST_STAGE/init" "$TEST_STAGE/bin/controller" "$TEST_STAGE/bin/worker"

cat > "$TEST_STAGE/etc/services.d/worker.conf" << 'EOF'
exec=/bin/worker
restart=always
EOF

cat > "$TEST_STAGE/etc/services.d/controller.conf" << 'EOF'
exec=/bin/controller
after=worker
restart=never
EOF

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

if grep -qF "[PASS] Supervised worker restarted with new PID" "$LOG" && \
   grep -qF "restarting in 1000ms" "$LOG" && \
   grep -qF "[INIT] Stopping service 'worker'" "$LOG" && \
   grep -qF "reboot: Power down" "$LOG"; then
    echo "[PASS] Service supervisor restart/backoff/stop verified in QEMU"
else
    echo "[FAIL] Service supervisor test failed (log: $LOG)"
    cat "$LOG"
    exit 1
fi
