#!/usr/bin/env bash
# Headless DRM/KMS test: boots QEMU with a virtio-gpu device (-display none -vga virtio),
# runs drmtest to fill the display with a solid color, captures the framebuffer via the
# QEMU monitor's screendump command, and verifies the resulting PPM image pixels.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-drm.log"
DUMP="$BUILD_DIR/test-drm.ppm"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

: > "$LOG"
rm -f "$DUMP"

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
    rm -f "$DUMP"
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

screendump() {
    local path=$1
    rm -f "$path"
    printf '\001c' >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    printf 'screendump %s\n' "$path" >&"$QIN"
    wait_for "(qemu)" "$STEP_TIMEOUT"
    printf '\001c' >&"$QIN"
    for _ in $(seq 30); do
        [ -s "$path" ] && return 0
        sleep 0.1
    done
    fail "screendump did not produce $path"
}

wait_for "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] booted to shell prompt with virtio-gpu"

check_command "ls /dev/dri" "card0"
check_command "ls /usr/share/fonts" "Inter-Regular.ttf"
check_command "ls /usr/share/fonts" "CascadiaMono.ttf"

# Fill the screen with a distinct solid color (#1188ee) and capture via QEMU screendump.
printf 'drmtest -c 1188ee -t 0\n' >&"$QIN"
wait_for "[OK] drmtest: /dev/dri/card0" "$STEP_TIMEOUT"
wait_for "color=#1188ee" "$STEP_TIMEOUT"
sleep 0.5

screendump "$DUMP"

python3 - "$DUMP" 0x11 0x88 0xee <<'EOF' || fail "screendump pixel verification failed"
import sys

path = sys.argv[1]
exp = (int(sys.argv[2], 0), int(sys.argv[3], 0), int(sys.argv[4], 0))

with open(path, "rb") as f:
    data = f.read()

# Parse P6 PPM header (skipping comments).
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
idx += 1  # single whitespace byte after maxval

magic, w_b, h_b, maxv_b = tokens
if magic != b"P6" or maxv_b != b"255":
    raise SystemExit(f"unexpected PPM header: {tokens}")
w, h = int(w_b), int(h_b)
pixels = data[idx:]
if w < 320 or h < 200 or len(pixels) < w * h * 3:
    raise SystemExit(f"unexpected dimensions/payload: {w}x{h}, {len(pixels)} bytes")

samples = [
    (0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1),
    (w // 2, h // 2), (w // 4, h // 3), (3 * w // 4, 2 * h // 3),
]
for x, y in samples:
    off = (y * w + x) * 3
    got = (pixels[off], pixels[off + 1], pixels[off + 2])
    if got != exp:
        raise SystemExit(f"pixel ({x},{y}) expected {exp}, got {got}")

print(f"[PASS] screendump verified {w}x{h} solid color #{exp[0]:02x}{exp[1]:02x}{exp[2]:02x}")
EOF

# Interrupt drmtest with Ctrl+C and verify clean CRTC restore and exit 0.
printf '\003' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "echo \$?" "0"

# Also verify timed run exits cleanly on its own.
check_command "drmtest -c 22aa44 -t 1 && echo timed_ok" "timed_ok"

# Double-buffered vblank-synced page flips: run 8 flips with a moving white bar over #224488,
# hold the final flipped back buffer, and verify both background and final bar position via screendump.
printf 'drmtest -f 8 -c 224488 -t 0\n' >&"$QIN"
wait_for "completed 8 vblank-synced page flips" "$STEP_TIMEOUT"
sleep 0.3

screendump "$DUMP"

python3 - "$DUMP" <<'EOF' || fail "double-buffer screendump verification failed"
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
pixels = data[idx:]

def px(x, y):
    off = (y * w + x) * 3
    return (pixels[off], pixels[off + 1], pixels[off + 2])

bg = (0x22, 0x44, 0x88)
bar = (0xff, 0xff, 0xff)
# Left side must be background; rightmost edge (final frame bar position) must be white.
for y in (0, h // 2, h - 1):
    if px(10, y) != bg:
        raise SystemExit(f"expected bg {bg} at (10,{y}), got {px(10, y)}")
    if px(w - 10, y) != bar:
        raise SystemExit(f"expected bar {bar} at ({w - 10},{y}), got {px(w - 10, y)}")

print(f"[PASS] double-buffered final flip verified ({w}x{h}: bg=#224488, bar=#ffffff at right edge)")
EOF

printf '\003' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "echo \$?" "0"

# Non-holding flip run exits on its own with status 0.
check_command "drmtest -f 5 && echo flips_ok" "flips_ok"

# Mode handling (7.3): list modes, reject unsupported mode, explicit mode selection, and live resize.
check_command "drmtest -l" "Virtual-1"
check_command "drmtest -l" "(preferred)"
check_command "drmtest -l" "1024x768@"
check_command "drmtest -m 9999x9999 || echo bad_mode_rejected" "not supported"

# Explicit mode selection: 800x600 solid #cc3311 verified by screendump dimensions and pixels.
printf 'drmtest -m 800x600 -c cc3311 -t 0\n' >&"$QIN"
wait_for "mode=800x600@" "$STEP_TIMEOUT"
sleep 0.3

screendump "$DUMP"

python3 - "$DUMP" 800 600 0xcc 0x33 0x11 <<'EOF' || fail "explicit 800x600 mode verification failed"
import sys

path = sys.argv[1]
exp_w, exp_h = int(sys.argv[2]), int(sys.argv[3])
exp = (int(sys.argv[4], 0), int(sys.argv[5], 0), int(sys.argv[6], 0))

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

w, h = int(tokens[1]), int(tokens[2])
if (w, h) != (exp_w, exp_h):
    raise SystemExit(f"expected {exp_w}x{exp_h}, got {w}x{h}")
pixels = data[idx:]
for x, y in ((0, 0), (w // 2, h // 2), (w - 1, h - 1)):
    off = (y * w + x) * 3
    got = (pixels[off], pixels[off + 1], pixels[off + 2])
    if got != exp:
        raise SystemExit(f"pixel ({x},{y}) expected {exp}, got {got}")

print(f"[PASS] explicit mode verified {w}x{h} solid color #{exp[0]:02x}{exp[1]:02x}{exp[2]:02x}")
EOF

printf '\003' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "echo \$?" "0"

# Dynamic resolution switch: start in native 1280x800, resize live to 1024x768, flip, verify screendump.
printf 'drmtest -f 4 -r 1024x768 -c 33aa55 -t 0\n' >&"$QIN"
wait_for "resized mode from 1280x800 to 1024x768@" "$STEP_TIMEOUT"
wait_for "completed 8 vblank-synced page flips (1024x768@" "$STEP_TIMEOUT"
sleep 0.3

screendump "$DUMP"

python3 - "$DUMP" <<'EOF' || fail "dynamic resize screendump verification failed"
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
if (w, h) != (1024, 768):
    raise SystemExit(f"expected resized 1024x768, got {w}x{h}")
pixels = data[idx:]
def px(x, y):
    off = (y * w + x) * 3
    return (pixels[off], pixels[off + 1], pixels[off + 2])

if px(10, h // 2) != (0x33, 0xaa, 0x55):
    raise SystemExit(f"expected bg (0x33,0xaa,0x55), got {px(10, h // 2)}")
if px(w - 10, h // 2) != (0xff, 0xff, 0xff):
    raise SystemExit(f"expected bar (0xff,0xff,0xff), got {px(w - 10, h // 2)}")

print("[PASS] dynamic resolution resize verified (1280x800 -> 1024x768, bg=#33aa55, bar=#ffffff)")
EOF

printf '\003' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "echo \$?" "0"

# Cursor test (7.9): software cursor verified pixel-for-pixel via screendump, then hardware cursor plane.
printf 'drmtest -P sw -c 114488 -t 0\n' >&"$QIN"
wait_for "software cursor active (pos=120,80)" "$STEP_TIMEOUT"
sleep 0.3

screendump "$DUMP"

python3 - "$DUMP" <<'EOF' || fail "software cursor screendump verification failed"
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
pixels = data[idx:]
def px(x, y):
    off = (y * w + x) * 3
    return (pixels[off], pixels[off + 1], pixels[off + 2])

if px(120, 80) != (0x14, 0x18, 0x20):
    raise SystemExit(f"expected cursor outline at (120,80), got {px(120, 80)}")
if px(122, 84) != (0xff, 0xff, 0xff):
    raise SystemExit(f"expected cursor interior at (122,84), got {px(122, 84)}")
if px(135, 80) != (0x11, 0x44, 0x88):
    raise SystemExit(f"expected transparent cursor corner bg at (135,80), got {px(135, 80)}")

print("[PASS] software cursor verified via screendump at (120,80)")
EOF

printf '\003' >&"$QIN"
wait_for "winlinux> " "$STEP_TIMEOUT"
check_command "echo \$?" "0"

# Hardware cursor plane on virtio-gpu (DRM_IOCTL_MODE_CURSOR2) + auto mode.
check_command "drmtest -P hw -c 114488 -t 1" "hardware cursor plane active"
check_command "drmtest -P auto -c 114488 -t 1" "cursor"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "DRM test passed."
