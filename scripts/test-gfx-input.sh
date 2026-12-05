#!/usr/bin/env bash
# Headless evdev input test: boots QEMU, runs /bin/inputtest with the Spanish layout,
# injects real PS/2 keyboard events (including ñ, dead-key é, AltGr+E = €) and PS/2 mouse
# movement/buttons via the QEMU monitor, and verifies normalized evdev output.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-gfx-input.log"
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

mon_cmds() {
    printf '\001c' >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    for cmd in "$@"; do
        printf '%s\n' "$cmd" >&"$QIN"
        wait_for "(qemu)" "$STEP_TIMEOUT"
    done
    printf '\001c' >&"$QIN"
}

wait_for "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] booted to shell prompt"

# Start inputtest with Spanish layout in background, logging output to /tmp/in.log.
printf 'inputtest -k es -t 20000 > /tmp/in.log &\n' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
sleep 0.5

# Verify inputtest initialized and opened keyboard + mouse.
printf 'cat /tmp/in.log\n' >&"$QIN"
wait_for "[OK] inputtest: ready" "$STEP_TIMEOUT"
wait_for "keymap=es" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] inputtest opened evdev keyboard and mouse with es keymap"

# Inject keyboard (ñ, dead acute + e = é, AltGr + e = €) and PS/2 mouse motion + scroll + click.
mon_cmds \
    "sendkey semicolon" \
    "sendkey apostrophe" \
    "sendkey e" \
    "sendkey alt_r-e" \
    "mouse_move 25 -15 1" \
    "mouse_button 1"
sleep 0.3
mon_cmds "mouse_button 0"

sleep 0.5

printf 'cat /tmp/in.log\n' >&"$QIN"
wait_for "utf8=ñ" "$STEP_TIMEOUT"
wait_for "utf8=é" "$STEP_TIMEOUT"
wait_for "utf8=€" "$STEP_TIMEOUT"
wait_for "MOTION dx=25 dy=-15" "$STEP_TIMEOUT"
wait_for "SCROLL dx=0 dy=" "$STEP_TIMEOUT"
wait_for "BUTTON code=272 state=1" "$STEP_TIMEOUT"
wait_for "BUTTON code=272 state=0" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] evdev keyboard (ñ, é, €) and mouse (motion, scroll, left button) verified in QEMU"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Evdev input test passed."
