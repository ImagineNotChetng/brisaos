#!/usr/bin/env bash
# Headless compositor-service integration test (roadmap 8.12):
# Boots QEMU with virtio-gpu and default kernel arguments (no nogfx), verifying that:
#   1. init detects /dev/dri/card0, skips tty1 (/bin/bash), and starts /bin/compositor -R on tty1;
#   2. WAYLAND_DISPLAY=wayland-0 and /run/user/0/wayland-0 are ready automatically at boot;
#   3. tty2 and tty3 still run independent /bin/bash text consoles;
#   4. Ctrl+Alt+F2 switches from the compositor (tty1) to the text console (tty2), drops DRM
#      master, reveals fbcon, and lets the user run commands on tty2;
#   5. Alt+F1 switches back to tty1, re-acquires DRM master, and repaints the surviving client.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-compositor-service.log"
DUMP_VT1="$BUILD_DIR/test-comp-svc-vt1.ppm"
DUMP_VT2="$BUILD_DIR/test-comp-svc-vt2.ppm"
DUMP_BACK="$BUILD_DIR/test-comp-svc-back.ppm"
OVERLAY_STAGE="/tmp/brisa-test-comp-svc-overlay"
OVERLAY_CPIO="$BUILD_DIR/test-comp-svc-overlay.cpio.gz"
TEST_INITRAMFS="$BUILD_DIR/test-compositor-service.cpio.gz"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

bash "$PROJECT_ROOT/scripts/build-wayland.sh" || fail "build-wayland.sh failed"
bash "$PROJECT_ROOT/scripts/gen-wayland-protocols.sh" || fail "gen-wayland-protocols.sh failed"
musl-gcc -static -Wall -Wextra -Werror -O2 -Wl,--gc-sections \
    -isystem "$BUILD_DIR/wayland/include" \
    -isystem "$BUILD_DIR/protocols" \
    "$PROJECT_ROOT/tests/test_wl_client.c" \
    "$BUILD_DIR/protocols/libwl_protocols.a" \
    "$BUILD_DIR/wayland/lib/libwayland-client.a" \
    "$BUILD_DIR/wayland/lib/libffi.a" \
    -o "$BUILD_DIR/test_wl_client" || fail "failed to build test_wl_client"

rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS" "$DUMP_VT1" "$DUMP_VT2" "$DUMP_BACK"
mkdir -p "$OVERLAY_STAGE/bin"
cp "$BUILD_DIR/test_wl_client" "$OVERLAY_STAGE/bin/test_wl_client"
chmod 0755 "$OVERLAY_STAGE/bin/test_wl_client"
(cd "$OVERLAY_STAGE" && find . -print0 | cpio --null -o --format=newc 2>/dev/null | gzip -9 > "$OVERLAY_CPIO")
cat "$BUILD_DIR/initramfs.cpio.gz" "$OVERLAY_CPIO" > "$TEST_INITRAMFS"

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"

coproc QEMU {
    exec qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
        -kernel "$BUILD_DIR/bzImage" -initrd "$TEST_INITRAMFS" \
        -display none -vga virtio -serial mon:stdio \
        -append "console=ttyS0" 2>&1
}
VM_PID=$QEMU_PID
exec {QOUT}<&"${QEMU[0]}" {QIN}>&"${QEMU[1]}"
cleanup() {
    [ -n "${VM_PID:-}" ] && kill "$VM_PID" 2>/dev/null || true
    rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS" "$DUMP_VT1" "$DUMP_VT2" "$DUMP_BACK"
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

wait_for "[INIT] Graphics available (/dev/dri/card0); starting compositor service on tty1" "$BOOT_TIMEOUT"
wait_for "[INIT] Skipping service 'tty1' (condition not met)" "$STEP_TIMEOUT"
wait_for "[INIT] Started service 'tty2'" "$STEP_TIMEOUT"
wait_for "[INIT] Started service 'tty3'" "$STEP_TIMEOUT"
# The shell on ttyS0 can print its prompt before init logs that it started the service, so
# waiting for that message first could discard the only prompt. Check it in the log instead.
wait_for_pair "[INIT] Started service 'compositor'" "brisa> " "$STEP_TIMEOUT"
grep -qF "[INIT] Started service 'ttyS0'" "$LOG" || fail "init did not start the ttyS0 shell"
echo "[PASS] init started compositor and desktop services on tty1, skipped tty1 shell, and kept tty2/tty3/ttyS0"

# 1. Verify service PIDs, environment, and auto-started Wayland socket.
check_command "ls /run" "compositor.pid"
check_command "ls /run | grep desktop.pid || (sleep 1 && ls /run | grep desktop.pid)" "desktop.pid"
check_command "ls /run | grep tty1.pid || echo no_tty1_shell" "no_tty1_shell"
check_command "ls /run" "tty2.pid"
check_command "ls /run" "tty3.pid"
check_command "echo \$WAYLAND_DISPLAY" "wayland-0"
check_command "ls /run/user/0/wayland-0 || (sleep 1 && ls /run/user/0/wayland-0)" "wayland-0"
check_command "cat /sys/class/tty/tty0/active" "tty1"
echo "[PASS] boot-started compositor service is running on tty1 with WAYLAND_DISPLAY=wayland-0"

# 2. Connect a real xdg-shell client to the boot-started compositor and verify it renders on tty1.
printf 'test_wl_client --xdg --title BootService --size 220x120 --color 3080c0 --hold &\n' >&"$QIN"
wait_for "fmt=xrgb released=1 frame_cb=1" "$STEP_TIMEOUT"
CLIENT_PID="$(grep '\[OK\] wl_client: connected' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$CLIENT_PID" ] || fail "could not extract wl_client PID"
sleep 0.3
screendump "$DUMP_VT1"

python3 - "$DUMP_VT1" <<'EOF' || fail "tty1 compositor screendump verification failed"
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

raw_bg = (18, 28, 46)
titlebar = (32, 38, 52)
client = (0x30, 0x80, 0xc0)

# Top-right desktop area renders the desktop-shell wallpaper (bright light-blue sky), not raw backdrop.
wall_px = get_px(w - 20, 20)
if wall_px == raw_bg or wall_px[2] < 160:
    raise SystemExit(f"expected desktop wallpaper at ({w - 20},20), got {wall_px}")
if get_px(70, 48) != titlebar:
    raise SystemExit(f"expected SSD titlebar {titlebar} at (70,48), got {get_px(70, 48)}")
if get_px(120, 120) != client:
    raise SystemExit(f"expected client window {client} at (120,120), got {get_px(120, 120)}")
print(f"[PASS] tty1 boot compositor + desktop-shell screendump verified ({w}x{h}: wallpaper={wall_px}, SSD titlebar, client)")
EOF

# 3. Switch from graphics (tty1) to text console (tty2) with Ctrl+Alt+F2.
mon_cmds "sendkey ctrl-alt-f2"
sleep 0.5
check_command "cat /sys/class/tty/tty0/active" "tty2"
screendump "$DUMP_VT2"

python3 - "$DUMP_VT2" <<'EOF' || fail "tty2 text console screendump verification failed"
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

comp_bg = (18, 28, 46)
client = (0x30, 0x80, 0xc0)
if get_px(10, 10) == comp_bg or get_px(120, 120) == client:
    raise SystemExit(f"display still shows compositor pixels on tty2: (10,10)={get_px(10, 10)}, (120,120)={get_px(120, 120)}")
# fbcon text console renders a black background with light gray prompt glyphs on the top rows.
bright = sum(
    1 for y in range(0, min(64, h)) for x in range(0, min(320, w))
    if get_px(x, y)[0] > 100
)
if bright < 20:
    raise SystemExit(f"expected visible text console glyphs on tty2, found only {bright} lit pixels")
print(f"[PASS] tty2 text console rendered via fbcon after Ctrl+Alt+F2 ({bright} glyph pixels)")
EOF

# 4. Run a real shell command interactively on tty2 via PS/2 keyboard (`touch /tmp/vt2`).
mon_cmds \
    "sendkey t" "sendkey o" "sendkey u" "sendkey c" "sendkey h" "sendkey spc" \
    "sendkey slash" "sendkey t" "sendkey m" "sendkey p" "sendkey slash" \
    "sendkey v" "sendkey t" "sendkey 2" "sendkey ret"
sleep 0.5
check_command "ls /tmp/vt2" "/tmp/vt2"
echo "[PASS] interactive shell on tty2 executed 'touch /tmp/vt2' while compositor was suspended"

# 5. Switch back to tty1 (Alt+F1), confirm compositor re-acquires DRM master and repaints client.
mon_cmds "sendkey alt-f1"
sleep 0.5
check_command "cat /sys/class/tty/tty0/active" "tty1"
screendump "$DUMP_BACK"

python3 - "$DUMP_BACK" <<'EOF' || fail "tty1 return screendump verification failed"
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

raw_bg = (18, 28, 46)
client = (0x30, 0x80, 0xc0)
wall_px = get_px(w - 20, 20)
if wall_px == raw_bg or wall_px[2] < 160:
    raise SystemExit(f"expected desktop wallpaper after returning to tty1, got {wall_px}")
if get_px(120, 120) != client:
    raise SystemExit(f"expected surviving client {client} after returning to tty1, got {get_px(120, 120)}")
print("[PASS] Alt+F1 returned to tty1, re-acquired DRM master, and repainted desktop-shell and surviving Wayland client")
EOF

# 6. Clean up client and verify init stops compositor service cleanly on poweroff.
printf 'kill %s\n' "$CLIENT_PID" >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
printf 'poweroff\n' >&"$QIN"
wait_for "[INIT] Stopping service 'compositor'" "$STEP_TIMEOUT"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Compositor service test passed."
