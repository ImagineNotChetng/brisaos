#!/usr/bin/env bash
# Boots the initramfs with an empty USB (xHCI) controller, then uses the QEMU monitor
# (multiplexed on stdio: Ctrl-A c) to hot-add and hot-remove USB devices, and checks that
# devd loads their drivers, creates and removes device nodes and /dev/disk/by-label links,
# and automounts USB drives under /media.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-hotplug.log"
USB_IMG="$BUILD_DIR/test-usb.img"
FAT_IMG="$BUILD_DIR/test-usb-fat.img"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

VM_PID=""
WORK="$(mktemp -d)"
cleanup() {
    [ -n "$VM_PID" ] && kill "$VM_PID" 2>/dev/null
    rm -rf "$WORK" "$USB_IMG" "$FAT_IMG"
}
trap cleanup EXIT

# A small unpartitioned ext4 "USB stick" labelled WLUSB with one known file.
mkdir -p "$WORK/usb"
echo "usb_hello_ok" > "$WORK/usb/hello.txt"
rm -f "$USB_IMG"
truncate -s 8M "$USB_IMG"
/sbin/mkfs.ext4 -q -F -L WLUSB -d "$WORK/usb" "$USB_IMG"

# A typical stick: MBR partition table with one FAT32 partition labelled WLFAT.
rm -f "$FAT_IMG"
truncate -s 40M "$FAT_IMG"
printf 'label: dos\nstart=2048, type=c\n' | sfdisk -q "$FAT_IMG"
truncate -s 39M "$WORK/fat.img"
/sbin/mkfs.vfat -F 32 -n WLFAT "$WORK/fat.img" >/dev/null
dd if="$WORK/fat.img" of="$FAT_IMG" bs=512 seek=2048 conv=notrunc status=none

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"
# loglevel=4 keeps informational kernel messages off the console: printed while a device is
# plugged in, they could split the devd line the test is waiting for.
coproc QEMU {
    exec qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
        -kernel "$BUILD_DIR/bzImage" -initrd "$BUILD_DIR/initramfs.cpio.gz" \
        -device qemu-xhci,id=xhci \
        -drive "if=none,id=usbstick,format=raw,file=$USB_IMG" \
        -drive "if=none,id=usbfat,format=raw,file=$FAT_IMG" \
        -nographic -vga none -append "console=ttyS0 loglevel=4" 2>&1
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

# Waits until both $1 and $2 appeared in either order, consuming through the later one.
wait_for_pair() {
    local a=$1 b=$2 deadline=$((SECONDS + $3)) chunk rc
    while [[ $BUF != *"$a"* || $BUF != *"$b"* ]]; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$a' and '$b'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$LOG"
        (( rc == 1 )) && [[ -z $chunk ]] && fail "QEMU exited while waiting for '$a' and '$b'"
    done
    local after_a=${BUF#*"$a"} after_b=${BUF#*"$b"}
    if (( ${#after_a} < ${#after_b} )); then BUF=$after_a; else BUF=$after_b; fi
}

check_command() {
    printf '%s\n' "$1" >&"$QIN"
    wait_for "$2" "$STEP_TIMEOUT"
    wait_for "brisa> " "$STEP_TIMEOUT"
    echo "[PASS] '$1' printed '$2'"
}

# Runs one QEMU monitor command, then switches the console back to the serial port.
monitor() {
    printf '\001c' >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    printf '%s\n' "$1" >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    printf '\001c' >&"$QIN"
}

wait_for_pair "[OK] devd: Listening for uevents" "brisa> " "$BOOT_TIMEOUT"
echo "[PASS] devd started and ran coldplug"

check_command "ls -l /dev/rtc" "lrwxrwxrwx"
check_command "ls -l /dev/rtc0" "crw-r--r--"
check_command "ls /dev/sda || echo no_usb_disk" "no_usb_disk"
check_command "lsmod" "e1000"
check_command "lsmod | grep usb_storage || echo no_usb_storage" "no_usb_storage"

check_command "lsinput | grep 'AT Translated'" "keyboard"
check_command "lsinput | grep PS/2" "mouse"

monitor "device_add usb-mouse,bus=xhci.0,id=usbmouse"
wait_for "[OK] devd: Added /dev/input/event" "$STEP_TIMEOUT"
printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "lsinput | grep 'QEMU USB Mouse'" "mouse"
echo "[PASS] hot-added USB mouse listed by lsinput"
monitor "device_del usbmouse"
wait_for "[OK] devd: Removed /dev/input/event" "$STEP_TIMEOUT"
printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "lsinput | grep 'QEMU USB Mouse' || echo mouse_gone" "mouse_gone"

monitor "device_add usb-storage,bus=xhci.0,drive=usbstick,id=usbdisk"
wait_for "[OK] devd: Added /dev/sda" "$STEP_TIMEOUT"
echo "[PASS] hot-added USB disk created /dev/sda"
wait_for "[OK] devd: Mounted /dev/sda on /media/WLUSB (ext4)" "$STEP_TIMEOUT"
echo "[PASS] USB disk automounted on /media/WLUSB"
printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "ls -l /dev/sda" "brw-rw----"
check_command "lsmod" "usb_storage"
check_command "ls /dev/disk/by-label" "WLUSB"
check_command "cat /media/WLUSB/hello.txt" "usb_hello_ok"
check_command "cat /proc/mounts" "/dev/sda /media/WLUSB ext4 rw,nosuid,nodev"

monitor "device_add usb-storage,bus=xhci.0,drive=usbfat,id=usbfatdisk"
wait_for "[OK] devd: Mounted /dev/sdb1 on /media/WLFAT (vfat)" "$STEP_TIMEOUT"
echo "[PASS] partitioned FAT32 USB stick automounted on /media/WLFAT"
printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "echo fat_write_ok > /media/WLFAT/note.txt && cat /media/WLFAT/note.txt" "fat_write_ok"

monitor "device_del usbdisk"
wait_for "[OK] devd: Unmounted /media/WLUSB" "$STEP_TIMEOUT"
wait_for "[OK] devd: Removed /dev/sda" "$STEP_TIMEOUT"
echo "[PASS] hot-removed USB disk was unmounted and /dev/sda removed"
monitor "device_del usbfatdisk"
wait_for "[OK] devd: Unmounted /media/WLFAT" "$STEP_TIMEOUT"
printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "ls /dev/sda || echo usb_gone" "usb_gone"
check_command "ls /dev/disk/by-label/WLUSB || echo label_gone" "label_gone"
check_command "grep /media /proc/mounts || echo no_media_mounts" "no_media_mounts"
check_command "ls /media/WLUSB || echo mountpoint_gone" "mountpoint_gone"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Hotplug test passed."
