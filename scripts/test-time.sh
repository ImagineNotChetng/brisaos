#!/usr/bin/env bash
# Boots the initramfs with the emulated RTC set to a fixed UTC time and checks that init sets
# the system clock from it and that `date` follows /etc/localtime.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-time.log"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"
coproc QEMU {
    exec qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
        -kernel "$BUILD_DIR/bzImage" -initrd "$BUILD_DIR/initramfs.cpio.gz" \
        -rtc base=2031-06-15T10:00:00 \
        -nographic -vga none -append "console=ttyS0" 2>&1
}
VM_PID=$QEMU_PID
exec {QOUT}<&"${QEMU[0]}" {QIN}>&"${QEMU[1]}"
trap 'kill "$VM_PID" 2>/dev/null' EXIT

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

check_command() {
    printf '%s\n' "$1" >&"$QIN"
    wait_for "$2" "$STEP_TIMEOUT"
    wait_for "winlinux> " "$STEP_TIMEOUT"
    echo "[PASS] '$1' printed '$2'"
}

wait_for "[OK] System clock set from RTC: 2031-06-15 10:00" "$BOOT_TIMEOUT"
echo "[PASS] init set the system clock from the RTC"
wait_for "winlinux> " "$BOOT_TIMEOUT"

check_command "date -u +%Y-%m-%d" "2031-06-15"
check_command "date" "UTC 2031"
check_command "ls /usr/share/zoneinfo/America/Argentina" "Buenos_Aires"
# 10:00 UTC is 12:00 summer time (CEST) in Madrid and 07:00 in Buenos Aires (UTC-3).
check_command "ln -sf /usr/share/zoneinfo/Europe/Madrid /etc/localtime && date +%H:%Z" "12:CEST"
check_command "ln -sf /usr/share/zoneinfo/America/Argentina/Buenos_Aires /etc/localtime && date +%H%z" "07-0300"
check_command "date -u +%H" "10"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Time test passed."
