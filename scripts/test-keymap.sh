#!/usr/bin/env bash
# Checks console keyboard layouts: loads us/es/latam with loadkeys, reads the kernel keymap
# back, and types real key presses into tty1 with the QEMU monitor's sendkey (multiplexed
# on the serial console: Ctrl-A c), so the tty1 shell writes what the layout produced.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-keymap.log"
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
    wait_for "winlinux> " "$STEP_TIMEOUT"
    echo "[PASS] '$1' printed '$2'"
}

# Presses each QEMU key name in "$@" on the emulated PS/2 keyboard (goes to tty1).
type_keys() {
    printf '\001c' >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    for key in "$@"; do
        printf 'sendkey %s\n' "$key" >&"$QIN"
        wait_for "(qemu)" "$STEP_TIMEOUT"
    done
    printf '\001c' >&"$QIN"
    sleep 0.5
    printf '\n' >&"$QIN"
    wait_for "winlinux> " "$STEP_TIMEOUT"
}

wait_for_pair "[OK] Loaded keymap 'us' (48 keys)" "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] boot loaded the keymap from /etc/keymap"
check_command "cat /etc/keymap" "us"
check_command "loadkeys -d 39" "39 ; : none"

# Spanish: ñ on the key right of L, dead acute + e = é, '>' is Shift+<, '/' is Shift+7.
check_command "loadkeys es" "[OK] Loaded keymap 'es' (48 keys)"
check_command "loadkeys -d 39" "39 ñ Ñ none"
check_command "loadkeys -d 18" "18 e E €"
check_command "loadkeys -d 40" "40 dead_acute dead_diaeresis {"
type_keys e c h o spc semicolon apostrophe e spc shift-less spc shift-7 t m p shift-7 k ret
check_command "cat /tmp/k" "ñé"
echo "[PASS] typing on tty1 with the es layout produced 'ñé'"

# Latin American: '@' is AltGr+Q.
check_command "loadkeys latam" "[OK] Loaded keymap 'latam' (48 keys)"
check_command "loadkeys -d 16" "16 q Q @"
type_keys e c h o spc alt_r-q spc shift-less spc shift-7 t m p shift-7 l ret
check_command "cat /tmp/l" "@"
echo "[PASS] typing on tty1 with the latam layout produced '@'"

check_command "loadkeys us" "[OK] Loaded keymap 'us' (48 keys)"
check_command "loadkeys -d 39" "39 ; : none"
check_command "loadkeys nosuchlayout" "loadkeys: cannot open /usr/share/keymaps/nosuchlayout.map"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Keymap test passed."
