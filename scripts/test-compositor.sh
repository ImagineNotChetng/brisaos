#!/usr/bin/env bash
# Headless compositor test (8.2 + 8.3): boots QEMU with virtio-gpu (-display none -vga virtio),
# runs /bin/compositor, connects real libwayland-client test binaries over $XDG_RUNTIME_DIR/wayland-0,
# verifies wl_shm buffer sharing (opaque XRGB8888 + premultiplied ARGB8888 alpha blending,
# wl_buffer.release, presentation-synced wl_surface.frame), abrupt disconnect cleanup, real PS/2
# mouse motion via QEMU screendump, clean socket teardown on SIGTERM, auto HW cursor, and
# crash-restart (-R) of a crashed compositor instance while the session keeps running (8.10).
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
bash "$PROJECT_ROOT/scripts/gen-wayland-protocols.sh" || fail "gen-wayland-protocols.sh failed"
musl-gcc -static -Wall -Wextra -Werror -O2 -Wl,--gc-sections \
    -isystem "$BUILD_DIR/wayland/include" \
    -isystem "$BUILD_DIR/protocols" \
    "$PROJECT_ROOT/tests/test_wl_client.c" \
    "$BUILD_DIR/protocols/libwl_protocols.a" \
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
        -append "console=ttyS0 nogfx" 2>&1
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

# 1. Connect real libwayland-client binary over /run/user/0/wayland-0 and verify wl_compositor, wl_output, xdg_output, wl_shm, wl_seat.
check_command "test_wl_client" "outputs=1 xdg_out=800x600+0+0"
check_command "echo \$?" "0"

# 2. Simulate an abrupt client disconnect right after SHM commit, then confirm next client works.
check_command "test_wl_client --crash" "[OK] wl_client: abrupt disconnect simulated"
check_command "test_wl_client" "repeat=25,400 buf=160x120 fmt=xrgb released=1 frame_cb=1"
echo "[PASS] compositor handled abrupt SHM client disconnect and accepted subsequent Wayland client"

# 3. Run two concurrent SHM clients (opaque XRGB8888 + 50% premultiplied ARGB8888) and verify pixels.
printf 'test_wl_client --label c1 --log-input --size 180x120 --color 208040 --hold &\n' >&"$QIN"
wait_for "fmt=xrgb released=1 frame_cb=1" "$STEP_TIMEOUT"
C1_PID="$(grep '\[OK\] wl_client: connected' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$C1_PID" ] || fail "could not extract first wl_client PID"

printf 'test_wl_client --label c2 --log-input --size 180x120 --color ff0000 --alpha 80 --hold &\n' >&"$QIN"
wait_for "fmt=argb released=1 frame_cb=1" "$STEP_TIMEOUT"
C2_PID="$(grep '\[OK\] wl_client: connected' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$C2_PID" ] || fail "could not extract second wl_client PID"
echo "[PASS] two concurrent Wayland SHM clients rendered (pids=$C1_PID,$C2_PID)"

# 4. Move pointer via real PS/2 mouse input and verify surfaces + alpha blending + cursor + damage via screendump.
mon_cmds "mouse_move 90 -60"
wait_for "pos=490,240" "$STEP_TIMEOUT"
screendump "$DUMP"

# 4b. Verify incremental partial damage on a subsequent small cursor move (<< full 800x600=480000 px).
mon_cmds "mouse_move 20 10"
wait_for "pos=510,250" "$STEP_TIMEOUT"
LAST_DMG="$(grep -o 'dmg=[0-9]\+' "$LOG" | tail -n 1 | cut -d= -f2)"
[ -n "$LAST_DMG" ] || fail "could not parse dmg= from compositor frame log"
(( LAST_DMG > 0 && LAST_DMG < 10000 )) || fail "expected small incremental cursor damage (<10000 px), got dmg=$LAST_DMG"
echo "[PASS] incremental damage tracking verified on pointer motion (dmg=$LAST_DMG / 480000 px)"

# 4c. Measure idle CPU usage (~0% CPU) and zero extra flips over a 2-second idle window with 2 active clients.
FLIPS_BEFORE="$(grep -o 'flips=[0-9]\+' "$LOG" | tail -n 1 | cut -d= -f2)"
printf 'cat /proc/%s/stat; sleep 2; cat /proc/%s/stat; echo IDLE_DONE\n' "$COMP_PID" "$COMP_PID" >&"$QIN"
wait_for "IDLE_DONE" "$STEP_TIMEOUT"
wait_for "winlinux> " "$STEP_TIMEOUT"
FLIPS_AFTER="$(grep -o 'flips=[0-9]\+' "$LOG" | tail -n 1 | cut -d= -f2)"
[ "$FLIPS_BEFORE" = "$FLIPS_AFTER" ] || fail "compositor rendered frames while idle (flips $FLIPS_BEFORE -> $FLIPS_AFTER)"
python3 - "$LOG" "$COMP_PID" <<'EOF' || fail "compositor idle CPU check failed"
import re, sys

log_path, pid = sys.argv[1], sys.argv[2]
with open(log_path, "r", errors="replace") as f:
    text = f.read()

pat = re.compile(rf"^{pid} \([^)]*\) (.*)$", re.M)
matches = pat.findall(text)
if len(matches) < 2:
    raise SystemExit(f"expected >= 2 /proc/{pid}/stat snapshots, found {len(matches)}")

def cpu_ticks(rest):
    fields = rest.split()
    # After "(comm) ", field 0 is state (stat field 3), so utime (14) = index 11, stime (15) = index 12.
    return int(fields[11]) + int(fields[12])

t0 = cpu_ticks(matches[-2])
t1 = cpu_ticks(matches[-1])
delta = t1 - t0
if delta < 0 or delta > 3:
    raise SystemExit(f"idle compositor used too much CPU: delta={delta} ticks over 2s (t0={t0}, t1={t1})")
print(f"[PASS] idle compositor CPU verified: delta={delta} ticks over 2s (~0% CPU, 0 idle flips)")
EOF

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

# 4d. Test real PS/2 pointer focus, click-to-focus, and keyboard routing across both Wayland clients.
# Use log-offset checks because mon_cmds() advances BUF across multiple monitor prompts.
wait_log_since() {
    local offset=$1 pattern=$2 deadline=$((SECONDS + $3)) chunk rc
    while ! tail -c +"$((offset + 1))" "$LOG" | grep -Fq "$pattern"; do
        [[ $BUF == *"Kernel panic"* ]] && fail "kernel panic"
        (( SECONDS >= deadline )) && fail "timed out waiting for '$pattern' in log"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$QOUT"
        rc=$?
        BUF+=$chunk
        printf '%s' "$chunk" >> "$LOG"
        (( rc == 1 )) && [[ -z $chunk ]] && fail "QEMU exited while waiting for '$pattern'"
    done
}

# Cursor is at (510,250). Move in <=120px PS/2 steps to (90,82) inside c1's exposed area [64..112)x[64..100).
MARK=$(wc -c < "$LOG")
mon_cmds "mouse_move -105 -42" "mouse_move -105 -42" "mouse_move -105 -42" "mouse_move -105 -42"
wait_log_since "$MARK" "[INPUT:c1] ptr_enter 26,18" "$STEP_TIMEOUT"
MARK=$(wc -c < "$LOG")
mon_cmds "mouse_button 1" "mouse_button 0"
wait_log_since "$MARK" "[INPUT:c2] kbd_leave" "$STEP_TIMEOUT"
wait_log_since "$MARK" "[INPUT:c1] kbd_enter" "$STEP_TIMEOUT"
wait_log_since "$MARK" "[INPUT:c1] ptr_button 272 0" "$STEP_TIMEOUT"
MARK=$(wc -c < "$LOG")
mon_cmds "sendkey a"
wait_log_since "$MARK" "[INPUT:c1] kbd_key 30 1" "$STEP_TIMEOUT"
wait_log_since "$MARK" "[INPUT:c1] kbd_key 30 0" "$STEP_TIMEOUT"
# Now click c2's exposed bottom-right at (260,200) and verify keyboard focus transfers back to c2.
MARK=$(wc -c < "$LOG")
mon_cmds "mouse_move 100 60" "mouse_move 70 58"
wait_log_since "$MARK" "[INPUT:c2] ptr_enter" "$STEP_TIMEOUT"
MARK=$(wc -c < "$LOG")
mon_cmds "mouse_button 1" "mouse_button 0"
wait_log_since "$MARK" "[INPUT:c1] kbd_leave" "$STEP_TIMEOUT"
wait_log_since "$MARK" "[INPUT:c2] kbd_enter" "$STEP_TIMEOUT"
wait_log_since "$MARK" "[INPUT:c2] ptr_button 272 0" "$STEP_TIMEOUT"
MARK=$(wc -c < "$LOG")
mon_cmds "sendkey b"
wait_log_since "$MARK" "[INPUT:c2] kbd_key 48 1" "$STEP_TIMEOUT"
wait_log_since "$MARK" "[INPUT:c2] kbd_key 48 0" "$STEP_TIMEOUT"
echo "[PASS] real QEMU pointer enter, click-to-focus, and keyboard routing verified across two clients"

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

# 5b. Launch an xdg-shell toplevel with default SSD titlebar + xdg_popup, verify pixels and Close button.
printf 'test_wl_client --xdg --popup --title WinLinux --label x1 --log-input --size 220x120 --color 3060a0 --hold &\n' >&"$QIN"
wait_for "[XDG:x1] popup cfg=10,30,100x60" "$STEP_TIMEOUT"
wait_for "fmt=xrgb released=1 frame_cb=2" "$STEP_TIMEOUT"
X1_PID="$(grep '\[OK\] wl_client: connected' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$X1_PID" ] || fail "could not extract xdg client PID"
screendump "$DUMP"

python3 - "$DUMP" <<'EOF' || fail "xdg SSD titlebar + popup screendump verification failed"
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

# Window placed at (64,64), SSD titlebar spans [64..284) x [32..64), active bg=(32,38,52), border=(96,165,250).
# Popup placed at parent+(10,30) = (74,94) size 100x60 in yellow (0xe8,0xc8,0x20) stacked above toplevel.
if get_px(64, 31) != (96, 165, 250):
    raise SystemExit(f"active SSD border mismatch at (64,31): {get_px(64, 31)}")
if get_px(70, 48) != (32, 38, 52):
    raise SystemExit(f"active SSD titlebar bg mismatch at (70,48): {get_px(70, 48)}")
title_lit = any(get_px(x, y) != (32, 38, 52) for y in range(38, 58) for x in range(76, 145))
if not title_lit:
    raise SystemExit("SSD titlebar title text was not rendered")
if get_px(100, 120) != (0xe8, 0xc8, 0x20):
    raise SystemExit(f"xdg_popup pixel mismatch at (100,120): {get_px(100, 120)}")
if get_px(220, 120) != (0x30, 0x60, 0xa0):
    raise SystemExit(f"xdg content pixel mismatch at (220,120): {get_px(220, 120)}")
print("[PASS] xdg-shell SSD titlebar, title text, active border, xdg_popup, and client content verified via screendump")
EOF

# Move cursor from (260,200) to SSD Close button at (264,48): dx=+4, dy=-152 -> two steps.
MARK=$(wc -c < "$LOG")
mon_cmds "mouse_move 4 -80" "mouse_move 0 -72" "mouse_button 1" "mouse_button 0"
wait_log_since "$MARK" "[XDG:x1] close" "$STEP_TIMEOUT"
wait_log_since "$MARK" "surfaces=0" "$STEP_TIMEOUT"
echo "[PASS] xdg-shell SSD close button cleanly closed client window"

# 6. Stop compositor cleanly via SIGTERM and confirm Unix socket is unlinked.
printf 'kill %s\n' "$COMP_PID" >&"$QIN"
wait_for_pair "[OK] compositor: exiting" "winlinux> " "$STEP_TIMEOUT"
check_command "ls /run/user/0 | grep wayland-0 || echo socket_removed" "socket_removed"

# 7. Verify HiDPI 150% fractional scaling (-S 150%) with wp_fractional_scale_v1 + zxdg_output_v1.
printf 'compositor -m 1280x800 -S 150%% -P sw -t 0 &\n' >&"$QIN"
wait_for "logical=853x533" "$STEP_TIMEOUT"
HD_PID="$(grep 'listening on .*scale=150%' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$HD_PID" ] || fail "could not extract HiDPI compositor PID from log"
check_command "test_wl_client" "xdg_out=853x533+0+0 mode=1280x800@"
check_command "test_wl_client" "scale=2 pref_scale=180"
printf 'kill %s\n' "$HD_PID" >&"$QIN"
wait_for_pair "[OK] compositor: exiting" "winlinux> " "$STEP_TIMEOUT"
echo "[PASS] HiDPI 150% fractional scaling verified in QEMU (logical=853x533, scale=2, pref_scale=180)"

# 8. Also verify per-output -o mode/position flag and native resolution with auto hardware cursor plane + timer exit.
check_command "compositor -o Virtual-1:800x600+0+0 -P auto -t 1" "cursor=hw"
check_command "echo \$?" "0"

# 9. Crash safety (8.10): with -R a keeper holds wayland-0; a crashed instance is restarted and new
# clients are served while the rest of the session (shell, other services) keeps running.
printf 'compositor -R -m 800x600 -P sw -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: keeper pid=" "$STEP_TIMEOUT"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
KEEP_PID="$(grep -o 'keeper pid=[0-9]\+' "$LOG" | tail -n 1 | cut -d= -f2)"
INST_PID="$(grep 'listening on wayland-0' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$KEEP_PID" ] && [ -n "$INST_PID" ] || fail "could not extract keeper/instance PIDs"
printf 'test_wl_client --xdg --popup --label k1 --size 200x100 --hold &\n' >&"$QIN"
wait_for "fmt=xrgb released=1 frame_cb=2" "$STEP_TIMEOUT"
printf 'kill -SEGV %s\n' "$INST_PID" >&"$QIN"
wait_for_pair "[ERR] compositor: instance pid=$INST_PID crashed (signal 11" "[OK] wl_client: compositor connection lost" "$STEP_TIMEOUT"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
NEW_PID="$(grep 'listening on wayland-0' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ "$NEW_PID" != "$INST_PID" ] || fail "compositor instance was not restarted"
check_command "test_wl_client" "buf=160x120 fmt=xrgb released=1 frame_cb=1"
check_command "echo session_alive" "session_alive"
printf 'kill %s\n' "$KEEP_PID" >&"$QIN"
wait_for_pair "[OK] compositor: exiting" "winlinux> " "$STEP_TIMEOUT"
check_command "ls /run/user/0 | grep wayland-0 || echo socket_removed" "socket_removed"
echo "[PASS] crashed compositor instance $INST_PID restarted as $NEW_PID by keeper $KEEP_PID; session survived"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Compositor test passed."
