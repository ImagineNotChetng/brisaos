#!/usr/bin/env bash
# Headless QEMU integration test for third-party Wayland client compatibility (8.11, ADR 0015):
# boots WinLinux with virtio-gpu (-display none -vga virtio), runs /bin/compositor, launches the
# unmodified third-party Wayland terminal emulator /bin/havoc running /bin/sh over a real PTY,
# verifies SSD titlebar + terminal prompt rendering via QEMU screendump, injects real PS/2 keyboard
# input (including Shift modifiers) through evdev -> compositor -> wl_keyboard/XKB -> havoc/libxkbcommon
# -> PTY -> /bin/sh, closes havoc cleanly with Alt+F4, and repeats under 150% HiDPI scaling
# (wp_viewporter + wp_fractional_scale_v1).
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-thirdparty.log"
DUMP_100="$BUILD_DIR/test-thirdparty-100.ppm"
DUMP_150="$BUILD_DIR/test-thirdparty-150.ppm"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

[ -f "$BUILD_DIR/bzImage" ] || fail "missing $BUILD_DIR/bzImage (run 'make kernel')"
[ -f "$BUILD_DIR/initramfs.cpio.gz" ] || fail "missing $BUILD_DIR/initramfs.cpio.gz (run 'make')"

rm -f "$DUMP_100" "$DUMP_150"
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
    rm -f "$DUMP_100" "$DUMP_150"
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

wait_for_pair() {
    local p1=$1 p2=$2 deadline=$((SECONDS + $3)) chunk rc r1 r2
    while [[ $BUF != *"$p1"* || $BUF != *"$p2"* ]]; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$p1' and '$p2'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$LOG"
        (( rc == 1 )) && [[ -z $chunk ]] && fail "QEMU exited while waiting for '$p1' and '$p2'"
    done
    r1=${BUF#*"$p1"}
    r2=${BUF#*"$p2"}
    if (( ${#r1} < ${#r2} )); then
        BUF=$r1
    else
        BUF=$r2
    fi
}

check_command() {
    printf '%s\n' "$1" >&"$QIN"
    wait_for "$2" "$STEP_TIMEOUT"
    wait_for "winlinux> " "$STEP_TIMEOUT"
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

verify_havoc_ppm() {
    local ppm=$1 pos_x=$2 pos_y=$3 scale_num=$4 scale_den=$5 label=$6
    python3 - "$ppm" "$pos_x" "$pos_y" "$scale_num" "$scale_den" "$label" <<'EOF' || fail "screendump check failed ($label)"
import sys

path = sys.argv[1]
pos_x = int(sys.argv[2])
pos_y = int(sys.argv[3])
s_num = int(sys.argv[4])
s_den = int(sys.argv[5])
label = sys.argv[6]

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

backdrop = (18, 28, 46)
assert px(5, 5) == backdrop, f"{label}: expected backdrop {backdrop} at (5,5), got {px(5, 5)}"

phys_x = (pos_x * s_num) // s_den
phys_y = (pos_y * s_num) // s_den
tb_h = (32 * s_num) // s_den

# 1. Verify active SSD titlebar (#202634 bg + #f1f5f9 Inter title glyphs for "havoc").
tb_bg = (32, 38, 52)
tb_bg_px = 0
tb_glyph_px = 0
for y in range(max(0, phys_y - tb_h + 2), max(0, phys_y - 2)):
    for x in range(max(0, phys_x + 4), min(w, phys_x + 220)):
        c = px(x, y)
        if c == tb_bg:
            tb_bg_px += 1
        elif max(c) > 150:
            tb_glyph_px += 1
assert tb_bg_px > 1500, f"{label}: missing active SSD titlebar bg (tb_bg_px={tb_bg_px})"
assert tb_glyph_px > 40, f"{label}: missing SSD titlebar text glyphs (tb_glyph_px={tb_glyph_px})"

# 2. Verify active SSD accent border along top of titlebar (#60a5fa).
border_col = (96, 165, 250)
accent = 0
for y in range(max(0, phys_y - tb_h - 4), max(0, phys_y - tb_h + 2)):
    for x in range(max(0, phys_x), min(w, phys_x + 220)):
        if px(x, y) == border_col:
            accent += 1
assert accent > 100, f"{label}: missing active SSD accent border (accent={accent})"

# 3. Verify havoc terminal interior (distinct non-backdrop background + rendered prompt/cursor).
bg_counts = {}
bright_fg = 0
x0 = max(0, phys_x + 6)
y0 = max(0, phys_y + 6)
x1 = min(w - 2, phys_x + 320)
y1 = min(h - 2, phys_y + 180)
for y in range(y0, y1):
    for x in range(x0, x1):
        c = px(x, y)
        if c != backdrop:
            bg_counts[c] = bg_counts.get(c, 0) + 1
            if max(c) >= 120:
                bright_fg += 1

total_non_backdrop = sum(bg_counts.values())
assert total_non_backdrop > 20000, f"{label}: havoc surface too empty ({total_non_backdrop} px)"
assert len(bg_counts) >= 2 and bright_fg >= 30, (
    f"{label}: expected terminal background + prompt glyphs (colors={len(bg_counts)}, bright_fg={bright_fg})"
)
print(
    f"[PASS] {label} screendump verified ({w}x{h}): SSD titlebar (bg={tb_bg_px}, glyphs={tb_glyph_px}, "
    f"border={accent}) + havoc terminal ({total_non_backdrop} px, fg={bright_fg})"
)
EOF
}

wait_for "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] booted to shell prompt with virtio-gpu"

check_command "havoc -v" "havoc 0.7.0-"
check_command "mkdir -p /tmp/havoc_100 /tmp/havoc_150 && echo dirs_ok" "dirs_ok"

# 1. Run compositor at 800x600 (100% scale) and launch unmodified havoc running /bin/sh.
printf 'compositor -m 800x600 -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1 pos=400,300 clients=0" "$STEP_TIMEOUT"
COMP_PID="$(grep '\[OK\] compositor: listening' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$COMP_PID" ] || fail "could not extract compositor PID"

printf 'sh -c "cd /tmp/havoc_100 && havoc /bin/sh" &\n' >&"$QIN"
wait_for "[COMP] client connected" "$STEP_TIMEOUT"
wait_for "mapped=1" "$STEP_TIMEOUT"
sleep 0.6

COMMIT_100="$(grep '\[COMP\] shm commit .*mapped=1' "$LOG" | tr -d '\r' | tail -n 1)"
POS_100="$(printf '%s\n' "$COMMIT_100" | grep -o 'pos=[0-9]\+,[0-9]\+' | cut -d= -f2)"
POS_X100="${POS_100%,*}"
POS_Y100="${POS_100#*,}"
[ -n "$POS_X100" ] && [ -n "$POS_Y100" ] || fail "could not parse havoc 100% pos from '$COMMIT_100'"
echo "[PASS] havoc mapped at 100% scale ($COMMIT_100)"

screendump "$DUMP_100"
verify_havoc_ppm "$DUMP_100" "$POS_X100" "$POS_Y100" 1 1 "havoc-100%"

# Type `echo havoc_ok $TERM > out` over real PS/2 keyboard into havoc's PTY shell.
type_keys e c h o spc h a v o c shift-minus o k spc shift-4 shift-t shift-e shift-r shift-m spc shift-dot spc o u t ret
sleep 0.5
printf '\n' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "cat /tmp/havoc_100/out" "havoc_ok xterm-256color"
echo "[PASS] real PS/2 input flowed through compositor -> wl_keyboard/XKB -> havoc/libxkbcommon -> PTY -> /bin/sh"

# Close havoc cleanly via Alt+F4 (xdg_toplevel.close) and confirm disconnect.
type_keys alt-f4
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"
wait_for "surfaces=0" "$STEP_TIMEOUT"
echo "[PASS] Alt+F4 closed havoc cleanly (surfaces=0)"

printf 'kill %s\n' "$COMP_PID" >&"$QIN"
wait_for_pair "[OK] compositor: exiting" "winlinux> " "$STEP_TIMEOUT"

# 2. Repeat under 150% HiDPI (1280x800) to verify wp_fractional_scale_v1 + wp_viewporter.
printf 'compositor -m 1280x800 -S 150%% -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1" "$STEP_TIMEOUT"
HD_PID="$(grep '\[OK\] compositor: listening' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$HD_PID" ] || fail "could not extract HiDPI compositor PID"

printf 'sh -c "cd /tmp/havoc_150 && havoc /bin/sh" &\n' >&"$QIN"
wait_for "[COMP] client connected" "$STEP_TIMEOUT"
wait_for "mapped=1" "$STEP_TIMEOUT"
sleep 0.6

COMMIT_150="$(grep '\[COMP\] shm commit .*mapped=1' "$LOG" | tr -d '\r' | tail -n 1)"
BUF_W150="$(printf '%s\n' "$COMMIT_150" | grep -o 'shm commit [0-9]\+x[0-9]\+' | awk '{print $3}' | cut -dx -f1)"
POS_150="$(printf '%s\n' "$COMMIT_150" | grep -o 'pos=[0-9]\+,[0-9]\+' | cut -d= -f2)"
POS_X150="${POS_150%,*}"
POS_Y150="${POS_150#*,}"
[ -n "$BUF_W150" ] && [ "$BUF_W150" -ge 900 ] || fail "expected HiDPI 150% buffer width >= 900, got '$COMMIT_150'"
echo "[PASS] havoc mapped at 150% HiDPI scale ($COMMIT_150)"

screendump "$DUMP_150"
verify_havoc_ppm "$DUMP_150" "$POS_X150" "$POS_Y150" 3 2 "havoc-150%"

type_keys e c h o spc h i d p i shift-minus o k spc shift-dot spc o u t ret
sleep 0.5
printf '\n' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "cat /tmp/havoc_150/out" "hidpi_ok"

type_keys alt-f4
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"
wait_for "surfaces=0" "$STEP_TIMEOUT"
echo "[PASS] Alt+F4 closed HiDPI havoc cleanly (surfaces=0)"

printf 'kill %s\n' "$HD_PID" >&"$QIN"
wait_for_pair "[OK] compositor: exiting" "winlinux> " "$STEP_TIMEOUT"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Third-party Wayland client test passed."
