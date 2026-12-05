#!/usr/bin/env bash
# GPU composition backend test (8.14): verifies dynamic Mesa/EGL/GLESv2/GBM deployment,
# software fallback on plain virtio-gpu (-B auto -> backend=sw, -B gpu fails cleanly),
# and GPU-composited rendering on virtio-gpu-gl with screenshot parity against software.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
SW_LOG="$BUILD_DIR/test-compositor-gpu-sw.log"
GL_LOG="$BUILD_DIR/test-compositor-gpu-gl.log"
SW_PPM="$BUILD_DIR/test-comp-gpu-sw.ppm"
GL_PPM="$BUILD_DIR/test-comp-gpu-gl.ppm"
GL_PNG="$BUILD_DIR/test-comp-gpu-gl.png"
DIFF_PNG="$BUILD_DIR/test-comp-gpu-diff.png"
OVERLAY_STAGE="/tmp/winlinux-test-comp-gpu-overlay"
OVERLAY_CPIO="$BUILD_DIR/test-comp-gpu-overlay.cpio.gz"
TEST_INITRAMFS="$BUILD_DIR/test-compositor-gpu.cpio.gz"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (sw log: $SW_LOG, gl log: $GL_LOG)"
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

rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS" "$SW_PPM" "$GL_PPM" "$GL_PNG" "$DIFF_PNG"
mkdir -p "$OVERLAY_STAGE/bin"
cp "$BUILD_DIR/test_wl_client" "$OVERLAY_STAGE/bin/test_wl_client"
chmod 0755 "$OVERLAY_STAGE/bin/test_wl_client"
(cd "$OVERLAY_STAGE" && find . -print0 | cpio --null -o --format=newc 2>/dev/null | gzip -9 > "$OVERLAY_CPIO")
cat "$BUILD_DIR/initramfs.cpio.gz" "$OVERLAY_CPIO" > "$TEST_INITRAMFS"

ACCEL_ARGS=()
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    ACCEL_ARGS=(-enable-kvm)
fi

VM_PID=""
cleanup() {
    [ -n "${VM_PID:-}" ] && kill "$VM_PID" 2>/dev/null || true
    rm -rf "$OVERLAY_STAGE" "$OVERLAY_CPIO" "$TEST_INITRAMFS"
}
trap cleanup EXIT

BUF=""
CUR_LOG="$SW_LOG"

wait_for() {
    local pattern=$1 deadline=$((SECONDS + $2)) chunk rc
    while [[ $BUF != *"$pattern"* ]]; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$pattern'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$CUR_LOG"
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

capture_gl_x11() {
    local win_name=$1 out_ppm=$2 display_var=$3
    python3 - "$win_name" "$out_ppm" "$display_var" <<'PY' || fail "X11 window capture failed for $win_name"
import ctypes, sys, time

win_name, out_ppm, dpy_name = sys.argv[1].encode(), sys.argv[2], sys.argv[3].encode()
x11 = ctypes.CDLL("libX11.so.6")
x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
x11.XDefaultRootWindow.restype = ctypes.c_ulong
x11.XGetImage.restype = ctypes.c_void_p
x11.XDestroyImage.argtypes = [ctypes.c_void_p]

class XWindowAttributes(ctypes.Structure):
    _fields_ = [
        ("x", ctypes.c_int), ("y", ctypes.c_int),
        ("width", ctypes.c_int), ("height", ctypes.c_int),
        ("border_width", ctypes.c_int), ("depth", ctypes.c_int),
        ("visual", ctypes.c_void_p), ("root", ctypes.c_ulong),
        ("c_class", ctypes.c_int), ("bit_gravity", ctypes.c_int),
        ("win_gravity", ctypes.c_int), ("backing_store", ctypes.c_int),
        ("backing_planes", ctypes.c_ulong), ("backing_pixel", ctypes.c_ulong),
        ("save_under", ctypes.c_int), ("colormap", ctypes.c_ulong),
        ("map_installed", ctypes.c_int), ("map_state", ctypes.c_int),
        ("all_event_masks", ctypes.c_long), ("your_event_mask", ctypes.c_long),
        ("do_not_propagate_mask", ctypes.c_long), ("override_redirect", ctypes.c_int),
        ("screen", ctypes.c_void_p),
    ]

class XImage(ctypes.Structure):
    _fields_ = [
        ("width", ctypes.c_int), ("height", ctypes.c_int),
        ("xoffset", ctypes.c_int), ("format", ctypes.c_int),
        ("data", ctypes.POINTER(ctypes.c_ubyte)),
        ("byte_order", ctypes.c_int), ("bitmap_unit", ctypes.c_int),
        ("bitmap_bit_order", ctypes.c_int), ("bitmap_pad", ctypes.c_int),
        ("depth", ctypes.c_int), ("bytes_per_line", ctypes.c_int),
        ("bits_per_pixel", ctypes.c_int),
    ]

dpy = x11.XOpenDisplay(dpy_name)
if not dpy:
    raise SystemExit("XOpenDisplay failed")
root = x11.XDefaultRootWindow(dpy)

def find_win(w):
    r, par = ctypes.c_ulong(), ctypes.c_ulong()
    ch, n = ctypes.POINTER(ctypes.c_ulong)(), ctypes.c_uint()
    if not x11.XQueryTree(dpy, ctypes.c_ulong(w), ctypes.byref(r), ctypes.byref(par), ctypes.byref(ch), ctypes.byref(n)):
        return None
    try:
        name = ctypes.c_char_p()
        x11.XFetchName(dpy, ctypes.c_ulong(w), ctypes.byref(name))
        attrs = XWindowAttributes()
        x11.XGetWindowAttributes(dpy, ctypes.c_ulong(w), ctypes.byref(attrs))
        if name.value and win_name in name.value and attrs.map_state == 2 and attrs.width == 800 and attrs.height == 600:
            return w
        for i in range(n.value):
            hit = find_win(ch[i])
            if hit:
                return hit
    finally:
        if ch:
            x11.XFree(ch)
    return None

target = None
for _ in range(40):
    target = find_win(root)
    if target:
        break
    time.sleep(0.1)
if not target:
    raise SystemExit(f"timed out waiting for 800x600 X11 window {win_name!r}")

time.sleep(0.3)
img_p = x11.XGetImage(dpy, ctypes.c_ulong(target), 0, 0, 800, 600, 0xffffffff, 2)
if not img_p:
    raise SystemExit("XGetImage failed")
im = ctypes.cast(img_p, ctypes.POINTER(XImage)).contents
stride = im.bytes_per_line
raw = bytes(im.data[:600 * stride])
x11.XDestroyImage(img_p)
x11.XCloseDisplay(dpy)

rgb = bytearray(800 * 600 * 3)
for y in range(600):
    row = raw[y * stride : y * stride + 800 * 4]
    out_off = y * 800 * 3
    rgb[out_off : out_off + 800 * 3 : 3] = row[2::4]
    rgb[out_off + 1 : out_off + 800 * 3 : 3] = row[1::4]
    rgb[out_off + 2 : out_off + 800 * 3 : 3] = row[0::4]

with open(out_ppm, "wb") as f:
    f.write(b"P6\n800 600\n255\n")
    f.write(rgb)
PY
}

GL_CAPTURE_MODE="mon"
GL_WIN_NAME=""
GL_X11_DISPLAY=""

run_parity_scene() {
    local expected_backend=$1 dump_path=$2

    printf 'compositor -m 800x600 -P sw -v -t 0 &\n' >&"$QIN"
    wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
    wait_for "$expected_backend" "$STEP_TIMEOUT"
    wait_for "[FRAME] flips=1 pos=400,300 clients=0" "$STEP_TIMEOUT"
    local comp_pid
    comp_pid="$(grep -o 'compositor: listening.*pid=[0-9]\+' "$CUR_LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
    [ -n "$comp_pid" ] || fail "could not extract compositor PID"
    echo "[PASS] compositor running ($expected_backend, pid=$comp_pid)"

    printf 'test_wl_client --label p1 --xdg --popup --title "GPU Parity" --size 260x160 --color 3366cc --hold &\n' >&"$QIN"
    wait_for "[XDG:p1] popup cfg=" "$STEP_TIMEOUT"
    wait_for "fmt=xrgb released=1 frame_cb=" "$STEP_TIMEOUT"
    local c1_pid
    c1_pid="$(grep '\[OK\] wl_client: connected' "$CUR_LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"

    printf 'test_wl_client --label p2 --xdg --title "Alpha" --size 180x110 --color ee4422 --alpha 80 --hold &\n' >&"$QIN"
    wait_for "fmt=argb released=1 frame_cb=1" "$STEP_TIMEOUT"
    local c2_pid
    c2_pid="$(grep '\[OK\] wl_client: connected' "$CUR_LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
    echo "[PASS] parity scene clients mapped (pids=$c1_pid,$c2_pid)"

    mon_cmds "mouse_move 90 -60"
    wait_for "pos=490,240" "$STEP_TIMEOUT"
    if [ "$GL_CAPTURE_MODE" = "x11" ]; then
        capture_gl_x11 "$GL_WIN_NAME" "$dump_path" "$GL_X11_DISPLAY"
    else
        screendump "$dump_path"
    fi
    echo "[PASS] captured $dump_path"

    printf 'kill %s %s %s; wait %s 2>/dev/null || true\n' "$c1_pid" "$c2_pid" "$comp_pid" "$comp_pid" >&"$QIN"
    wait_for "[OK] compositor: exiting (flips=" "$STEP_TIMEOUT"
    wait_for "winlinux> " "$STEP_TIMEOUT"
    check_command "ls /run/user/0 | grep wayland-0 || echo socket_unlinked" "socket_unlinked"
}

# --- Part 1: plain virtio-gpu (software fallback) ---
CUR_LOG="$SW_LOG"
: > "$SW_LOG"
coproc QEMU_SW {
    exec qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
        -kernel "$BUILD_DIR/bzImage" -initrd "$TEST_INITRAMFS" \
        -display none -vga virtio -serial mon:stdio \
        -append "console=ttyS0 nogfx" 2>&1
}
VM_PID=$QEMU_SW_PID
exec {QOUT}<&"${QEMU_SW[0]}" {QIN}>&"${QEMU_SW[1]}"

wait_for "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] booted plain virtio-gpu for software fallback check"

check_command "ls /lib/ld-musl-x86_64.so.1 /lib/libEGL.so.1 /lib/libGLESv2.so.2 /lib/libgbm.so.1 /lib/gbm/dri_gbm.so" "dri_gbm.so"
check_command "compositor -B gpu -t 1 || echo gpu_rejected" "gpu_rejected"

run_parity_scene "backend=sw" "$SW_PPM"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
for _ in $(seq "$STEP_TIMEOUT"); do
    kill -0 "$VM_PID" 2>/dev/null || break
    sleep 1
done
VM_PID=""
exec {QOUT}<&- {QIN}>&-
echo "[PASS] plain virtio-gpu software fallback verified"

# --- Part 2: virtio-gpu-gl (GPU composited + screenshot parity) ---
if ! qemu-system-x86_64 -device help 2>/dev/null | grep -q 'virtio-gpu-gl-pci'; then
    echo "[SKIP] QEMU build lacks virtio-gpu-gl-pci; GPU test skipped"
    exit 0
fi

GL_DISPLAY_ARGS=()
GL_ENV=()
RENDER_NODES=(/dev/dri/renderD*)
if [ -r "${RENDER_NODES[0]:-}" ] && [ -w "${RENDER_NODES[0]:-}" ] && \
   qemu-system-x86_64 -display help 2>/dev/null | grep -q 'egl-headless'; then
    GL_DISPLAY_ARGS=(-display egl-headless)
elif [ -n "${DISPLAY:-}" ] || [ -S /mnt/wslg/.X11-unix/X0 ]; then
    GL_X11_DISPLAY="${DISPLAY:-:0}"
    GL_WIN_NAME="winlinux-gpu-$$"
    GL_CAPTURE_MODE="x11"
    GL_DISPLAY_ARGS=(-name "$GL_WIN_NAME" -display sdl,gl=on)
    GL_ENV=(env "DISPLAY=$GL_X11_DISPLAY" "SDL_VIDEODRIVER=x11" "LIBGL_ALWAYS_SOFTWARE=${LIBGL_ALWAYS_SOFTWARE:-1}")
else
    echo "[SKIP] no host /dev/dri/renderD* or X11 DISPLAY for virtio-gpu-gl; GPU parity skipped"
    exit 0
fi

CUR_LOG="$GL_LOG"
: > "$GL_LOG"
BUF=""
coproc QEMU_GL {
    exec "${GL_ENV[@]}" qemu-system-x86_64 "${ACCEL_ARGS[@]}" -m 512M \
        -kernel "$BUILD_DIR/bzImage" -initrd "$TEST_INITRAMFS" \
        "${GL_DISPLAY_ARGS[@]}" -vga none -device virtio-gpu-gl-pci -serial mon:stdio \
        -append "console=ttyS0 nogfx" 2>&1
}
VM_PID=$QEMU_GL_PID
exec {QOUT}<&"${QEMU_GL[0]}" {QIN}>&"${QEMU_GL[1]}"

wait_for "winlinux> " "$BOOT_TIMEOUT"
echo "[PASS] booted virtio-gpu-gl (${GL_DISPLAY_ARGS[*]})"

check_command "compositor -B sw -m 800x600 -P sw -t 1" "backend=sw"
run_parity_scene "backend=gpu(virgl" "$GL_PPM"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
for _ in $(seq "$STEP_TIMEOUT"); do
    kill -0 "$VM_PID" 2>/dev/null || break
    sleep 1
done
VM_PID=""
exec {QOUT}<&- {QIN}>&-

python3 "$PROJECT_ROOT/scripts/screenshot-compare.py" "$GL_PPM" "$SW_PPM" \
    --name "compositor-gpu-parity" --channel-tol 6 --max-diff-pct 0.5 \
    --actual-out "$GL_PNG" --diff-out "$DIFF_PNG" || fail "GPU vs SW screenshot mismatch"

rm -f "$SW_PPM" "$GL_PPM" "$GL_PNG" "$DIFF_PNG"
echo "GPU compositor test passed."
