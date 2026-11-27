#!/usr/bin/env bash
# Headless compositor test (8.2 + 8.3): boots QEMU with virtio-gpu (-display none -vga virtio),
# runs /bin/compositor, connects real libwayland-client test binaries over $XDG_RUNTIME_DIR/wayland-0,
# verifies wl_shm buffer sharing (opaque XRGB8888 + premultiplied ARGB8888 alpha blending,
# wl_buffer.release, presentation-synced wl_surface.frame), abrupt disconnect cleanup, real PS/2
# mouse motion via QEMU screendump, clean socket teardown on SIGTERM, and auto HW cursor.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-compositor.log"
DUMP="$BUILD_DIR/test-compositor.ppm"
DUMP_CLEAN="$BUILD_DIR/test-compositor-clean.ppm"
OVERLAY_STAGE="/tmp/winlinux-test-comp-overlay"
OVERLAY_CPIO="$BUILD_DIR/test-comp-overlay.cpio.gz"
TEST_INITRAMFS="$BUILD_DIR/test-compositor.cpio.gz"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

bash "$PROJECT_ROOT/scripts/build-wayland.sh" || fail "build-wayland.sh failed"
musl-gcc -static -Wall -Wextra -Werror -O2 -Wl,--gc-sections \
    -isystem "$BUILD_DIR/wayland/include" \
    "$PROJECT_ROOT/tests/test_wl_client.c" \
    "$BUILD_DIR/wayland/lib/libwayland-client.a" \
    "$BUILD_DIR/wayland/lib/libffi.a" \
    -o "$BUILD_DIR/test_wl_client" || fail "failed to build test_wl_client"

rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS" "$DUMP" "$DUMP_CLEAN"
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
    rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS" "$DUMP" "$DUMP_CLEAN"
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

# Wait until both patterns have appeared in any order, advancing past the later one.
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

check_command "echo \$XDG_RUNTIME_DIR" "/run/user/0"

# Start compositor in background at 800x600 with software cursor so screendump verifies surfaces + cursor.
printf 'compositor -m 800x600 -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1 pos=400,300 clients=0" "$STEP_TIMEOUT"
COMP_PID="$(grep -o 'pid=[0-9]\+' "$LOG" | tail -n 1 | cut -d= -f2)"
[ -n "$COMP_PID" ] || fail "could not extract compositor PID from log"
echo "[PASS] compositor started (pid=$COMP_PID), opened wayland-0 socket, and presented initial vblank frame"

check_command "ls /run/user/0" "wayland-0"

# 1. Connect real libwayland-client binary over /run/user/0/wayland-0 and verify wl_compositor, wl_output, wl_shm.
check_command "test_wl_client" "shm=argb,xrgb buf=160x120 fmt=xrgb released=1 frame_cb=1"
check_command "echo \$?" "0"

# 2. Simulate an abrupt client disconnect right after SHM commit, then confirm next client works.
check_command "test_wl_client --crash" "[OK] wl_client: abrupt disconnect simulated"
check_command "test_wl_client" "released=1 frame_cb=1"
echo "[PASS] compositor handled abrupt SHM client disconnect and accepted subsequent Wayland client"

# 3. Run two concurrent SHM clients (opaque XRGB8888 + 50% premultiplied ARGB8888) and verify pixels.
printf 'test_wl_client --size 180x120 --color 208040 --hold &\n' >&"$QIN"
wait_for "fmt=xrgb released=1 frame_cb=1" "$STEP_TIMEOUT"
C1_PID="$(grep '\[OK\] wl_client: connected' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$C1_PID" ] || fail "could not extract first wl_client PID"

printf 'test_wl_client --size 180x120 --color ff0000 --alpha 80 --hold &\n' >&"$QIN"
wait_for "fmt=argb released=1 frame_cb=1" "$STEP_TIMEOUT"
C2_PID="$(grep '\[OK\] wl_client: connected' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$C2_PID" ] || fail "could not extract second wl_client PID"
echo "[PASS] two concurrent Wayland SHM clients rendered (pids=$C1_PID,$C2_PID)"

# 4. Move pointer via real PS/2 mouse input and verify surfaces + alpha blending + cursor via screendump.
mon_cmds "mouse_move 90 -60"
wait_for "pos=490,240" "$STEP_TIMEOUT"
screendump "$DUMP"

python3 - "$DUMP" <<'EOF' || fail "compositor SHM screendump verification failed"
import sys

with open(sys.argv[1], "rb") as f:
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

w, h = int(tokens[1]), int(tokens[2])
if (w, h) != (800, 600):
    raise SystemExit(f"expected 800x600, got {w}x{h}")
px = data[idx:]

def get_px(x, y):
    off = (y * w + x) * 3
    return (px[off], px[off + 1], px[off + 2])

bg = (18, 28, 46)
white = (255, 255, 255)
c1_opaque = (0x20, 0x80, 0x40)
# 50% premultiplied red (a=128, r=128, g=0, b=0) over c1 (32,128,64) and over bg (18,28,46)
c2_over_c1 = (144, 64, 32)
c2_over_bg = (137, 14, 23)

if get_px(10, 10) != bg:
    raise SystemExit(f"backdrop mismatch at (10,10): {get_px(10, 10)}")
if get_px(80, 80) != c1_opaque:
    raise SystemExit(f"client 1 XRGB8888 mismatch at (80,80): {get_px(80, 80)} != {c1_opaque}")
if get_px(150, 140) != c2_over_c1:
    raise SystemExit(f"client 2 ARGB8888 over client 1 mismatch at (150,140): {get_px(150, 140)} != {c2_over_c1}")
if get_px(270, 140) != c2_over_bg:
    raise SystemExit(f"client 2 ARGB8888 over backdrop mismatch at (270,140): {get_px(270, 140)} != {c2_over_bg}")
if get_px(403, 307) != bg:
    raise SystemExit(f"old cursor position not cleared at (403,307): {get_px(403, 307)}")
if get_px(493, 247) != white:
    raise SystemExit(f"moved cursor interior mismatch at (493,247): {get_px(493, 247)}")

print("[PASS] compositor screendump verified: XRGB8888 surface, premultiplied ARGB8888 blending, and cursor")
EOF

# 5. Terminate both SHM clients and confirm their surfaces disappear from screen.
printf 'kill %s %s\n' "$C1_PID" "$C2_PID" >&"$QIN"
wait_for_pair "surfaces=0" "winlinux> " "$STEP_TIMEOUT"
screendump "$DUMP_CLEAN"

python3 - "$DUMP_CLEAN" <<'EOF' || fail "compositor surface cleanup screendump verification failed"
import sys

with open(sys.argv[1], "rb") as f:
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

w, h = int(tokens[1]), int(tokens[2])
px = data[idx:]

def get_px(x, y):
    off = (y * w + x) * 3
    return (px[off], px[off + 1], px[off + 2])

bg = (18, 28, 46)
for pt in ((80, 80), (150, 140), (270, 140)):
    if get_px(*pt) != bg:
        raise SystemExit(f"surface pixel not cleared at {pt}: {get_px(*pt)} != {bg}")
print("[PASS] compositor cleared client SHM surfaces after disconnect")
EOF

# 6. Stop compositor cleanly via SIGTERM and confirm Unix socket is unlinked.
printf 'kill %s\n' "$COMP_PID" >&"$QIN"
wait_for_pair "[OK] compositor: exiting" "winlinux> " "$STEP_TIMEOUT"
check_command "ls /run/user/0 | grep wayland-0 || echo socket_removed" "socket_removed"

# 7. Also verify native resolution with auto hardware cursor plane + timer exit.
check_command "compositor -P auto -t 1" "cursor=hw"
check_command "echo \$?" "0"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Compositor test passed."
