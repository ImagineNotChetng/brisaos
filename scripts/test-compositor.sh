#!/usr/bin/env bash
# Headless compositor core test (8.2): boots QEMU with virtio-gpu (-display none -vga virtio),
# runs /bin/compositor, connects real libwayland-client test binaries over $XDG_RUNTIME_DIR/wayland-0,
# simulates an abrupt client disconnect, injects real PS/2 mouse motion and verifies the composited
# framebuffer via QEMU screendump, checks clean socket teardown on SIGTERM, and verifies auto HW cursor.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-compositor.log"
DUMP="$BUILD_DIR/test-compositor.ppm"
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

rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS" "$DUMP"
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
    rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS" "$DUMP"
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

# Start compositor in background at 800x600 with software cursor so screendump verifies cursor + backdrop.
printf 'compositor -m 800x600 -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1 pos=400,300 clients=0" "$STEP_TIMEOUT"
COMP_PID="$(grep -o 'pid=[0-9]\+' "$LOG" | tail -n 1 | cut -d= -f2)"
[ -n "$COMP_PID" ] || fail "could not extract compositor PID from log"
echo "[PASS] compositor started (pid=$COMP_PID), opened wayland-0 socket, and presented initial vblank frame"

check_command "ls /run/user/0" "wayland-0"

# 1. Connect real libwayland-client binary over /run/user/0/wayland-0 and verify wl_compositor + wl_output.
check_command "test_wl_client" "[OK] wl_client: connected make=WinLinux output=Virtual-1 mode=800x600@"
check_command "echo \$?" "0"

# 2. Simulate an abrupt client disconnect, then confirm a fresh client still connects cleanly.
check_command "test_wl_client --crash" "[OK] wl_client: abrupt disconnect simulated"
check_command "test_wl_client" "frame_cb=1"
echo "[PASS] compositor handled abrupt client disconnect and accepted subsequent Wayland client"

# 3. Move pointer via real PS/2 mouse input and verify vblank-synced redraw via QEMU screendump.
mon_cmds "mouse_move 90 -60"
wait_for "pos=490,240" "$STEP_TIMEOUT"
screendump "$DUMP"

python3 - "$DUMP" <<'EOF' || fail "compositor screendump verification failed"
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
if get_px(10, 10) != bg:
    raise SystemExit(f"backdrop mismatch at (10,10): {get_px(10, 10)}")
if get_px(403, 307) != bg:
    raise SystemExit(f"old cursor position not cleared at (403,307): {get_px(403, 307)}")
if get_px(493, 247) != white:
    raise SystemExit(f"moved cursor interior mismatch at (493,247): {get_px(493, 247)}")

print("[PASS] compositor screendump verified: 800x600 backdrop #121c2e and moved cursor at (490,240)")
EOF

# 4. Stop compositor cleanly via SIGTERM and confirm Unix socket is unlinked.
printf 'kill %s\n' "$COMP_PID" >&"$QIN"
wait_for "[OK] compositor: exiting" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "ls /run/user/0 | grep wayland-0 || echo socket_removed" "socket_removed"

# 5. Also verify native resolution with auto hardware cursor plane + timer exit.
check_command "compositor -P auto -t 1" "cursor=hw"
check_command "echo \$?" "0"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Compositor test passed."
