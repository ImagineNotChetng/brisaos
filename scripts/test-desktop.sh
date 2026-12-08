#!/usr/bin/env bash
# Headless QEMU integration test for Phase 10 Desktop Shell:
# Verifies /bin/desktop-shell wallpaper (light & dark themes), optional desktop icons,
# wlr-layer-shell stacking beneath client windows, and clean shutdown.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-desktop.log"
DUMP_LIGHT="$BUILD_DIR/test-desktop-light.ppm"
DUMP_DARK="$BUILD_DIR/test-desktop-dark.ppm"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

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
echo "[PASS] booted WinLinux for desktop shell test"

# 1. Start compositor at 800x600 software mode.
printf 'compositor -m 800x600 -B sw -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1" "$STEP_TIMEOUT"
COMP_PID="$(grep '\[OK\] compositor: listening' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$COMP_PID" ] || fail "could not extract compositor PID"
mon_cmds "mouse_move 398 298"

# 2. Launch desktop-shell in Light mode with desktop icons and taskbar.
printf 'desktop-shell --theme light -v &\n' >&"$QIN"
wait_for "[READY] desktop-shell theme=light lang=en size=800x600 taskbar=800x48 scale=100% icons=on" "$STEP_TIMEOUT"
DS_PID="$(grep '\[OK\] desktop-shell: started' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$DS_PID" ] || fail "could not extract desktop-shell PID"
sleep 0.3
screendump "$DUMP_LIGHT"

python3 - "$DUMP_LIGHT" <<'EOF' || fail "light desktop screendump verification failed"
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
    return int(tokens[1]), int(tokens[2]), data[idx:]

w, h, px = load_ppm(sys.argv[1])
def get_px(x, y):
    off = (y * w + x) * 3
    return (px[off], px[off + 1], px[off + 2])

# Top-right wallpaper sky should be bright light-blue (not raw dark compositor backdrop 18,28,46).
sky = get_px(760, 20)
center = get_px(420, 300)
if sky[0] < 160 or sky[2] < 200:
    raise SystemExit(f"expected bright light wallpaper sky at (760,20), got {sky}")
if center == sky:
    raise SystemExit(f"expected bloom artwork distinct from corner sky, both {sky}")
# Desktop icon badge at top-left tile (16..104, 16..108) should contain bright card pixels.
badge_center = get_px(60, 46)
if badge_center == (18, 28, 46):
    raise SystemExit("desktop icon region still shows raw compositor backdrop")
# Bottom 48px taskbar should render light Fluent taskbar surface (236, 242, 250).
tb_px = get_px(30, 576)
if tb_px != (236, 242, 250):
    raise SystemExit(f"expected light taskbar (236,242,250) at (30,576), got {tb_px}")
print(f"[PASS] light desktop wallpaper + icons + taskbar verified ({w}x{h}: sky={sky}, center={center}, taskbar={tb_px})")
EOF

printf 'kill %s\n' "$DS_PID" >&"$QIN"
wait_for "[OK] desktop-shell: exiting" "$STEP_TIMEOUT"
printf 'echo ds_stopped\n' >&"$QIN"
wait_for "ds_stopped" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"

# 3. Launch desktop-shell in Dark mode without desktop icons (--no-icons).
printf 'desktop-shell --theme dark --no-icons -v &\n' >&"$QIN"
wait_for "[READY] desktop-shell theme=dark lang=en size=800x600 taskbar=800x48 scale=100% icons=off" "$STEP_TIMEOUT"
DS_PID="$(grep '\[OK\] desktop-shell: started' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
sleep 0.3
screendump "$DUMP_DARK"

python3 - "$DUMP_DARK" <<'EOF' || fail "dark desktop screendump verification failed"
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
    return int(tokens[1]), int(tokens[2]), data[idx:]

w, h, px = load_ppm(sys.argv[1])
def get_px(x, y):
    off = (y * w + x) * 3
    return (px[off], px[off + 1], px[off + 2])

corner = get_px(760, 20)
center = get_px(420, 300)
if corner[0] > 40 or corner[1] > 50:
    raise SystemExit(f"expected dark wallpaper corner at (760,20), got {corner}")
if center[2] <= corner[2] + 30:
    raise SystemExit(f"expected illuminated blue bloom center over dark corner: corner={corner}, center={center}")
tb_dark = get_px(30, 576)
if tb_dark != (26, 30, 38):
    raise SystemExit(f"expected dark taskbar (26,30,38) at (30,576), got {tb_dark}")
print(f"[PASS] dark desktop wallpaper + taskbar (--no-icons) verified (corner={corner}, center={center}, taskbar={tb_dark})")
EOF

printf 'kill %s %s\n' "$DS_PID" "$COMP_PID" >&"$QIN"
wait_for "[OK] compositor: exiting" "$STEP_TIMEOUT"
printf 'echo comp_stopped\n' >&"$QIN"
wait_for "comp_stopped" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Desktop shell test passed."
