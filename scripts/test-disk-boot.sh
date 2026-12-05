#!/usr/bin/env bash
# Boots a copy of build/winlinux.img twice in QEMU serial mode to verify:
#   Boot 1: e2fsck, switch_root onto ext4, fstab mounts, /var/log, zram0, write file, clean poweroff.
#   Boot 2: e2fsck clean after poweroff, written file and logs persist across reboot, and a
#           USB stick plugged in before power-on is automounted during coldplug.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
DISK_COPY="$BUILD_DIR/test-disk-persist.img"
USB_IMG="$BUILD_DIR/test-disk-usb.img"
LOG="$BUILD_DIR/test-disk-boot.log"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

VM_PID=""
cleanup() {
    [ -n "$VM_PID" ] && kill "$VM_PID" 2>/dev/null || true
    rm -f "$DISK_COPY" "$USB_IMG"
}
trap cleanup EXIT

cp "$BUILD_DIR/winlinux.img" "$DISK_COPY"
: > "$LOG"
rm -f "$USB_IMG"
truncate -s 16M "$USB_IMG"
/sbin/mkfs.vfat -n BOOTUSB "$USB_IMG" >/dev/null
EXTRA_ARGS=()

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

BUF=""
QOUT=""
QIN=""

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

start_vm() {
    BUF=""
    coproc QEMU {
        exec qemu-system-x86_64 \
            "${ACCEL_ARGS[@]}" \
            -m 512M \
            -kernel "$BUILD_DIR/bzImage" \
            -initrd "$BUILD_DIR/initramfs.cpio.gz" \
            -drive "file=$DISK_COPY,format=raw,if=virtio" \
            "${EXTRA_ARGS[@]}" \
            -nographic -vga none \
            -append "console=ttyS0 root=LABEL=winlinux-root rw" 2>&1
    }
    VM_PID=$QEMU_PID
    exec {QOUT}<&"${QEMU[0]}" {QIN}>&"${QEMU[1]}"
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

poweroff_vm() {
    printf 'poweroff\n' >&"$QIN"
    wait_for "[INIT] Remounted / read-only" "$STEP_TIMEOUT"
    wait_for "reboot: Power down" "$STEP_TIMEOUT"
    for _ in $(seq "$STEP_TIMEOUT"); do
        kill -0 "$VM_PID" 2>/dev/null || break
        sleep 1
    done
    kill -0 "$VM_PID" 2>/dev/null && fail "QEMU did not exit after poweroff"
    VM_PID=""
    exec {QOUT}<&- {QIN}>&-
}

# --- Boot 1: verify initial disk boot and write a persistent file ---
start_vm
wait_for "[OK] Filesystem check passed (/dev/vda2)" "$BOOT_TIMEOUT"
echo "[PASS] boot 1: e2fsck passed before mounting root"
wait_for "[INIT] Switching root to /dev/vda2 (ext4)..." "$STEP_TIMEOUT"
echo "[PASS] boot 1: initramfs resolved LABEL=winlinux-root and switched root"
wait_for "Boot Successful" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: disk /sbin/init reached shell prompt"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/ ext4 rw," "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: / is mounted as ext4 (rw)"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/var/tmp tmpfs" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: /var/tmp mounted from /etc/fstab"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/boot/efi vfat" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: /boot/efi (ESP) mounted from /etc/fstab"

printf 'ls /var/log\n' >&"$QIN"
wait_for "init.log" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: /var/log/init.log present"

printf 'cat /var/log/kern.log\n' >&"$QIN"
wait_for "Linux version" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: /var/log/kern.log persisted kernel log"

printf 'cat /proc/swaps\n' >&"$QIN"
wait_for "/dev/zram0" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: /dev/zram0 swap active"

printf 'ls /dev/disk/by-label\n' >&"$QIN"
wait_for "winlinux-root" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: devd created /dev/disk/by-label/winlinux-root"

printf 'mkdir -p /var/lib && echo persist_v05_ok > /var/lib/persist_test && echo persist_written\n' >&"$QIN"
wait_for "persist_written" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 1: wrote persistent file /var/lib/persist_test"

poweroff_vm
echo "[PASS] boot 1: clean poweroff"

# --- Boot 2: verify clean fsck and persistent file/logs survive reboot ---
EXTRA_ARGS=(-device qemu-xhci,id=xhci -drive "if=none,id=usbstick,format=raw,file=$USB_IMG"
            -device usb-storage,bus=xhci.0,drive=usbstick)
start_vm
wait_for "[OK] Filesystem check passed (/dev/vda2)" "$BOOT_TIMEOUT"
echo "[PASS] boot 2: e2fsck clean after reboot"
wait_for "winlinux> " "$STEP_TIMEOUT"

printf 'cat /var/lib/persist_test\n' >&"$QIN"
wait_for "persist_v05_ok" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 2: /var/lib/persist_test persisted across poweroff"

printf 'grep -n "WinLinux init log" /var/log/init.log | tail -n 1 | grep -v "^1:"\n' >&"$QIN"
wait_for "=== WinLinux init log ===" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 2: /var/log/init.log accumulated across both boots"

printf 'cat /proc/mounts\n' >&"$QIN"
wait_for "/dev/sda /media/BOOTUSB vfat" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] boot 2: USB stick present at power-on was automounted on /media/BOOTUSB"

poweroff_vm
echo "[PASS] boot 2: clean poweroff"
