#!/usr/bin/env bash
# Boots build/winlinux.img in QEMU serial mode and verifies switch_root onto ext4.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LOG="$PROJECT_ROOT/build/test-disk-boot.log"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

: > "$LOG"
coproc QEMU { exec bash "$PROJECT_ROOT/scripts/run-qemu.sh" disk-serial 2>&1; }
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

wait_for "[OK] Filesystem check passed (/dev/vda2)" "$BOOT_TIMEOUT"
echo "[PASS] e2fsck passed before mounting root"
wait_for "[INIT] Switching root to /dev/vda2 (ext4)..." "$STEP_TIMEOUT"
echo "[PASS] initramfs resolved LABEL=winlinux-root and switched root"
wait_for "Boot Successful" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] disk /sbin/init reached shell prompt"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/ ext4 rw," "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] / is mounted as ext4 (rw)"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/var/tmp tmpfs" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] /var/tmp mounted from /etc/fstab"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/boot/efi vfat" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] /boot/efi (ESP) mounted from /etc/fstab"

printf 'ls /var/log\n' >&"$QIN"
wait_for "init.log" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] /var/log/init.log present"

printf 'cat /var/log/kern.log\n' >&"$QIN"
wait_for "Linux version" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] /var/log/kern.log persisted kernel log"

printf 'cat /proc/swaps\n' >&"$QIN"
wait_for "/dev/zram0" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] /dev/zram0 swap active"

printf 'poweroff\n' >&"$QIN"
wait_for "[INIT] Remounted / read-only" "$STEP_TIMEOUT"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
for _ in $(seq "$STEP_TIMEOUT"); do
    kill -0 "$VM_PID" 2>/dev/null || break
    sleep 1
done
kill -0 "$VM_PID" 2>/dev/null && fail "QEMU did not exit after poweroff"
echo "[PASS] disk clean poweroff"
