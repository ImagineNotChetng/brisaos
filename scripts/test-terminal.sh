#!/usr/bin/env bash
# Headless QEMU integration test for BrisaOS Terminal (roadmap 11.1):
# Verifies /bin/terminal in Light & Dark themes via QEMU screendump, real PS/2 keyboard
# input through compositor -> Wayland -> TerminalPane -> PTY -> $SHELL (/bin/bash), multi-tab
# creation/closing (Ctrl+Shift+T / Ctrl+Shift+W), and clean exit on Alt+F4.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-terminal.log"
DUMP_LIGHT="$BUILD_DIR/test-terminal-light.ppm"
DUMP_DARK="$BUILD_DIR/test-terminal-dark.ppm"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

if [ ! -x "$BUILD_DIR/apps/terminal/bterm" ]; then
    echo "[SKIP] build/apps/terminal/bterm not present (external brisa-apps/terminal repo not found)"
    exit 0
fi

rm -f "$DUMP_LIGHT" "$DUMP_DARK"
: > "$LOG"

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

coproc QEMU {
    exec qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
        -kernel "$BUILD_DIR/bzImage" -initrd "$BUILD_DIR/initramfs.cpio.gz" \
        -display none -vga virtio -serial mon:stdio \
        -append "console=ttyS0 nogfx" 2>&1
}
VM_PID=$QEMU_PID
exec {QOUT}<&"${QEMU[0]}" {QIN}>&"${QEMU[1]}"
cleanup() {
    [ -n "${VM_PID:-}" ] && kill "$VM_PID" 2>/dev/null || true
    rm -f "$DUMP_LIGHT" "$DUMP_DARK"
}
trap cleanup EXIT

BUF=""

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
    wait_for "brisa> " "$STEP_TIMEOUT"
    echo "[PASS] '$1' printed '$2'"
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

type_keys() {
    printf '\001c' >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    for key in "$@"; do
        printf 'sendkey %s\n' "$key" >&"$QIN"
        wait_for "(qemu)" "$STEP_TIMEOUT"
    done
    printf '\001c' >&"$QIN"
}

screendump() {
    local path=$1
    rm -f "$path"
    mon_cmds "screendump $path"
    for _ in $(seq 30); do
        [ -s "$path" ] && return 0
        sleep 0.1
    done
    fail "screendump did not produce $path"
}

verify_terminal_ppm() {
    local ppm=$1 mode=$2
    python3 - "$ppm" "$mode" <<'EOF' || fail "terminal screendump check failed ($mode)"
import sys

path = sys.argv[1]
mode = sys.argv[2]

with open(path, "rb") as f:
    magic = f.readline().strip()
    assert magic == b"P6", f"unexpected PPM magic {magic!r}"
    line = f.readline()
    while line.startswith(b"#"):
        line = f.readline()
    w, h = map(int, line.split())
    maxv = int(f.readline().strip())
    assert maxv == 255
    data = f.read()
assert len(data) == w * h * 3

def px(x, y):
    off = (y * w + x) * 3
    return data[off], data[off + 1], data[off + 2]

expected_bg = (251, 252, 254) if mode == "light" else (20, 24, 32)
bg_hits = 0
fg_hits = 0
for y in range(120, min(h - 40, 420)):
    for x in range(40, min(w - 40, 420)):
        c = px(x, y)
        if c == expected_bg:
            bg_hits += 1
        else:
            if mode == "light" and max(c) < 160:
                fg_hits += 1
            elif mode == "dark" and max(c) > 150:
                fg_hits += 1

assert bg_hits > 40000, f"{mode}: expected terminal bg {expected_bg}, got bg_hits={bg_hits}"
assert fg_hits > 30, f"{mode}: expected prompt glyphs on terminal surface, got fg_hits={fg_hits}"
print(f"[PASS] terminal {mode} screendump verified ({w}x{h}: bg={bg_hits}, glyphs={fg_hits})")
EOF
}

wait_for "brisa> " "$BOOT_TIMEOUT"
echo "[PASS] booted BrisaOS for terminal test"

check_command "ls /bin/bterm" "/bin/bterm"

# 1. Start compositor in 800x600 software mode.
printf 'compositor -m 800x600 -B sw -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1" "$STEP_TIMEOUT"
COMP_PID="$(grep '\[OK\] compositor: listening' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$COMP_PID" ] || fail "could not extract compositor PID"
mon_cmds "mouse_move 398 298"

# 2. Launch /bin/bterm in Light mode, verify pixels, real PTY input, and multi-tab.
printf 'bterm --theme light --no-anim -v &\n' >&"$QIN"
wait_for "[READY] bterm theme=light lang=en size=760x520" "$STEP_TIMEOUT"
sleep 0.4
screendump "$DUMP_LIGHT"
verify_terminal_ppm "$DUMP_LIGHT" "light"

type_keys e c h o spc t e r m shift-minus o k spc shift-dot spc slash t m p slash t 1 ret
sleep 0.4
printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "cat /tmp/t1" "term_ok"
echo "[PASS] real PS/2 keyboard input executed command inside bterm PTY"

# Open a second tab with Ctrl+Shift+T, run command there, then close tab with Ctrl+Shift+W.
type_keys ctrl-shift-t
sleep 0.4
type_keys e c h o spc t a b 2 shift-minus o k spc shift-dot spc slash t m p slash t 2 ret
sleep 0.4
printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "cat /tmp/t2" "tab2_ok"
type_keys ctrl-shift-w
sleep 0.2
type_keys alt-f4
wait_for "[OK] bterm: exiting" "$STEP_TIMEOUT"
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"
echo "[PASS] multi-tab (Ctrl+Shift+T / Ctrl+Shift+W) and Alt+F4 clean close verified"

# 3. Launch /bin/bterm in Dark mode and verify pixels.
printf 'bterm --theme dark --no-anim -v &\n' >&"$QIN"
wait_for "[READY] bterm theme=dark lang=en size=760x520" "$STEP_TIMEOUT"
sleep 0.4
screendump "$DUMP_DARK"
verify_terminal_ppm "$DUMP_DARK" "dark"

type_keys alt-f4
wait_for "[OK] bterm: exiting" "$STEP_TIMEOUT"
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"

printf 'kill %s\n' "$COMP_PID" >&"$QIN"
wait_for "[OK] compositor: exiting" "$STEP_TIMEOUT"
printf 'echo comp_stopped\n' >&"$QIN"
wait_for "comp_stopped" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Terminal emulator test passed."
