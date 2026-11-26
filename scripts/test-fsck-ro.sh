#!/usr/bin/env bash
# Verifies that an e2fsck failure (exit >= 4) falls back to mounting / read-only.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
TEST_STAGE="/tmp/winlinux-test-fsck-ro"
TEST_INITRAMFS="$BUILD_DIR/test-fsck-ro.cpio.gz"
LOG="$BUILD_DIR/test-fsck-ro.log"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

cleanup() {
    [ -n "${VM_PID:-}" ] && kill "$VM_PID" 2>/dev/null || true
    rm -rf "$TEST_STAGE" "$TEST_INITRAMFS" "$BUILD_DIR/test-fail-e2fsck" "$BUILD_DIR/test-fail-e2fsck.c"
}
trap cleanup EXIT

cat > "$BUILD_DIR/test-fail-e2fsck.c" <<'EOF'
int main(void) { return 4; }
EOF
musl-gcc -static -Wall -Wextra -Werror -O2 "$BUILD_DIR/test-fail-e2fsck.c" -o "$BUILD_DIR/test-fail-e2fsck"

rm -rf "$TEST_STAGE"
mkdir -p "$TEST_STAGE"/{dev,proc,sbin,sys}
cp "$BUILD_DIR/init" "$TEST_STAGE/init"
cp "$BUILD_DIR/test-fail-e2fsck" "$TEST_STAGE/sbin/e2fsck"
chmod 0755 "$TEST_STAGE/init" "$TEST_STAGE/sbin/e2fsck"
(cd "$TEST_STAGE" && find . -print0 | cpio --null -o --format=newc | gzip -9 > "$TEST_INITRAMFS")

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"
coproc QEMU {
    exec qemu-system-x86_64 \
        "${ACCEL_ARGS[@]}" \
        -m 512M \
        -kernel "$BUILD_DIR/bzImage" \
        -initrd "$TEST_INITRAMFS" \
        -drive "file=$BUILD_DIR/winlinux.img,format=raw,if=virtio" \
        -snapshot \
        -nographic \
        -append "console=ttyS0 root=LABEL=winlinux-root rw" 2>&1
}
VM_PID=$QEMU_PID
exec {QOUT}<&"${QEMU[0]}" {QIN}>&"${QEMU[1]}"

BUF=""

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

wait_for() {
    local pattern=$1 deadline=$((SECONDS + $2)) chunk rc
    while [[ $BUF != *"$pattern"* ]]; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$pattern'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$LOG"
        (( rc == 1 )) && [[ -z $chunk && $BUF != *"$pattern"* ]] && fail "QEMU exited while waiting for '$pattern'"
    done
    BUF=${BUF#*"$pattern"}
}

wait_for "[ERR] Filesystem check failed (/dev/vda2); mounting read-only" "$BOOT_TIMEOUT"
echo "[PASS] fsck failure triggered read-only fallback"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] system booted to shell in read-only fallback"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/ ext4 ro," "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] / is mounted read-only (ro)"

printf 'touch /ro_probe; echo rc:$?\n' >&"$QIN"
wait_for "rc:1" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] writes to / fail on read-only fallback"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
for _ in $(seq "$STEP_TIMEOUT"); do
    kill -0 "$VM_PID" 2>/dev/null || break
    sleep 1
done
kill -0 "$VM_PID" 2>/dev/null && fail "QEMU did not exit after poweroff"
echo "[PASS] read-only fallback clean poweroff"
