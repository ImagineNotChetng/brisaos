#!/usr/bin/env bash
# Headless graphics demo test (7.11): boots QEMU with virtio-gpu (-display none -vga virtio),
# runs /bin/gfxdemo, captures initial and post-mouse-move QEMU screendumps, verifies that the
# window card, text, and cursor follow the mouse at the display's refresh rate, tests Esc exit,
# and verifies hardware cursor auto mode.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-gfxdemo.log"
DUMP1="$BUILD_DIR/test-gfxdemo-1.ppm"
DUMP2="$BUILD_DIR/test-gfxdemo-2.ppm"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"
rm -f "$DUMP1" "$DUMP2"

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
    rm -f "$DUMP1" "$DUMP2"
}
trap cleanup EXIT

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

mon_cmds() {
    printf '\001c' >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    for cmd in "$@"; do
        printf '%s\n' "$cmd" >&"$QIN"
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

wait_for "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] booted to shell prompt with virtio-gpu"

# Launch gfxdemo at 800x600 with software cursor so screendump captures window + text + cursor.
printf 'gfxdemo -m 800x600 -P sw -x 400 -y 300 -v -t 0\n' >&"$QIN"
wait_for "[OK] gfxdemo: ready (mode=800x600@" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1 pos=400,300 win=220,282 btn=0" "$STEP_TIMEOUT"
echo "[PASS] gfxdemo rendered initial vblank-synced frame at (400,300)"

screendump "$DUMP1"

# Move mouse via PS/2 and press left button; verify window tracks pointer on vblank flip.
mon_cmds "mouse_move 110 -70"
wait_for "pos=510,230 win=330,212" "$STEP_TIMEOUT"
mon_cmds "mouse_button 1"
wait_for "pos=510,230 win=330,212 btn=1" "$STEP_TIMEOUT"
echo "[PASS] gfxdemo followed mouse to (510,230) with left click highlight"

screendump "$DUMP2"

# Release button and exit via Esc key over PS/2 keyboard.
mon_cmds "mouse_button 0" "sendkey esc"
wait_for "[OK] gfxdemo: exiting" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "echo \$?" "0"

# Verify both captured screendumps (dimensions, window move, text ink, cursor, click accent).
python3 - "$DUMP1" "$DUMP2" <<'EOF' || fail "gfxdemo screendump verification failed"
import sys

def load_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    idx = 0
    tokens = []
    while len(tokens) < 4:
        while idx < len(data) and data[idx:idx+1].isspace():
            idx += 1
        if data[idx:idx+1] == b"#":
            idx = data.index(b"\n", idx) + 1
            continue
        start = idx
        while idx < len(data) and not data[idx:idx+1].isspace():
            idx += 1
        tokens.append(data[start:idx])
    idx += 1
    if tokens[0] != b"P6" or tokens[3] != b"255":
        raise SystemExit(f"unexpected PPM header: {tokens}")
    w, h = int(tokens[1]), int(tokens[2])
    px = data[idx:]
    if len(px) < w * h * 3:
        raise SystemExit(f"truncated PPM payload in {path}")
    return w, h, px

def get_px(w, px, x, y):
    off = (y * w + x) * 3
    return (px[off], px[off + 1], px[off + 2])

w1, h1, p1 = load_ppm(sys.argv[1])
w2, h2, p2 = load_ppm(sys.argv[2])
if (w1, h1) != (800, 600) or (w2, h2) != (800, 600):
    raise SystemExit(f"expected 800x600, got {w1}x{h1} and {w2}x{h2}")

bg = (18, 28, 46)
win_body = (32, 37, 48)
accent = (76, 194, 255)
white = (255, 255, 255)

# Frame 1: backdrop, window at (220,282), title text ink, cursor at (400,300).
if get_px(w1, p1, 10, 10) != bg:
    raise SystemExit(f"frame1 backdrop mismatch: {get_px(w1, p1, 10, 10)}")
if get_px(w1, p1, 230, 462) != win_body:
    raise SystemExit(f"frame1 window body mismatch: {get_px(w1, p1, 230, 462)}")
if get_px(w1, p1, 403, 307) != white:
    raise SystemExit(f"frame1 cursor arrow mismatch: {get_px(w1, p1, 403, 307)}")

title_ink = sum(
    1 for y in range(290, 312) for x in range(256, 410)
    if get_px(w1, p1, x, y)[0] > 200
)
if title_ink < 80:
    raise SystemExit(f"frame1 expected rendered title text, got only {title_ink} bright pixels")

# Frame 2: window moved to (330,212), old lower-left area restored to backdrop, accent border on, cursor at (510,230).
if get_px(w2, p2, 230, 462) != bg:
    raise SystemExit(f"frame2 old window area not cleared: {get_px(w2, p2, 230, 462)}")
if get_px(w2, p2, 510, 212) != accent:
    raise SystemExit(f"frame2 clicked window border mismatch: {get_px(w2, p2, 510, 212)}")
if get_px(w2, p2, 513, 237) != white:
    raise SystemExit(f"frame2 moved cursor arrow mismatch: {get_px(w2, p2, 513, 237)}")

print("[PASS] gfxdemo screendumps verified: initial window+text+cursor and mouse-followed clicked window")
EOF

# Also verify default native resolution with auto hardware cursor plane + timed exit.
check_command "gfxdemo -P auto -t 1" "cursor=hw"
check_command "echo \$?" "0"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Graphics demo test passed."
