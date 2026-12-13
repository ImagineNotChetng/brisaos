#!/usr/bin/env bash
# Headless QEMU integration test for Brisa Settings (roadmap 11.3):
# Verifies /bin/settings in Light & Dark themes via QEMU screendump, real PS/2 keyboard
# navigation (Ctrl+K search palette -> "acento" -> Personalization jump), Spanish localization,
# desktop-shell inotify live config reload, and clean Alt+F4 exit.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-settings.log"
DUMP_LIGHT="$BUILD_DIR/test-settings-light.ppm"
DUMP_SEARCH="$BUILD_DIR/test-settings-search.ppm"
DUMP_JUMP="$BUILD_DIR/test-settings-jump.ppm"
DUMP_DARK="$BUILD_DIR/test-settings-dark.ppm"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

if [ ! -x "$BUILD_DIR/apps/settings/settings" ]; then
    echo "[SKIP] build/apps/settings/settings not present (external brisa-apps/settings repo not found)"
    exit 0
fi

rm -f "$DUMP_LIGHT" "$DUMP_SEARCH" "$DUMP_JUMP" "$DUMP_DARK"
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
    rm -f "$DUMP_LIGHT" "$DUMP_SEARCH" "$DUMP_JUMP" "$DUMP_DARK"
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

verify_settings_ppm() {
    local ppm=$1 mode=$2
    python3 - "$ppm" "$mode" <<'EOF' || fail "settings screendump check failed ($mode)"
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

luma_sum = 0.0
count = 0
glyph_hits = 0
for y in range(80, min(h - 60, 520)):
    for x in range(40, min(w - 40, 740)):
        off = (y * w + x) * 3
        r, g, b = data[off], data[off + 1], data[off + 2]
        luma = 0.299 * r + 0.587 * g + 0.114 * b
        luma_sum += luma
        count += 1
        if mode == "light" and luma < 140:
            glyph_hits += 1
        elif mode == "dark" and luma > 140:
            glyph_hits += 1

avg = luma_sum / count
if mode == "light":
    assert avg > 175.0, f"light: expected bright Fluent surface, got avg_luma={avg:.1f}"
else:
    assert avg < 95.0, f"dark: expected dark Fluent surface, got avg_luma={avg:.1f}"
assert glyph_hits > 150, f"{mode}: expected visible UI glyphs/icons, got glyph_hits={glyph_hits}"
print(f"[PASS] settings {mode} screendump verified ({w}x{h}: avg_luma={avg:.1f}, glyphs={glyph_hits})")
EOF
}

verify_ppm_diff() {
    local a=$1 b=$2 min_diff=$3 label=$4
    python3 - "$a" "$b" "$min_diff" "$label" <<'EOF' || fail "screendump diff check failed ($label)"
import sys

def read_ppm(p):
    with open(p, "rb") as f:
        assert f.readline().strip() == b"P6"
        line = f.readline()
        while line.startswith(b"#"):
            line = f.readline()
        w, h = map(int, line.split())
        assert int(f.readline().strip()) == 255
        return w, h, f.read()

w1, h1, d1 = read_ppm(sys.argv[1])
w2, h2, d2 = read_ppm(sys.argv[2])
min_diff = int(sys.argv[3])
label = sys.argv[4]
assert (w1, h1) == (w2, h2)
diffs = 0
for i in range(0, len(d1), 3):
    if d1[i:i+3] != d2[i:i+3]:
        diffs += 1
assert diffs >= min_diff, f"{label}: expected >= {min_diff} changed pixels, got {diffs}"
print(f"[PASS] {label} visual change verified ({diffs} pixels changed)")
EOF
}

wait_for "brisa> " "$BOOT_TIMEOUT"
echo "[PASS] booted BrisaOS for settings test"

check_command "ls /bin/settings" "/bin/settings"
check_command "cat /usr/share/apps/settings.app" "org.brisa.settings"

# 1. Start compositor at 800x600 software mode and verify compositor-ctl.sock exists.
printf 'compositor -m 800x600 -B sw -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1" "$STEP_TIMEOUT"
COMP_PID="$(grep '\[OK\] compositor: listening' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$COMP_PID" ] || fail "could not extract compositor PID"
check_command "ls /run/user/0/compositor-ctl.sock" "compositor-ctl.sock"
mon_cmds "mouse_move 398 298"

# 2. Start desktop-shell in Light mode and verify inotify live reload on theme.conf.
printf 'desktop-shell --theme light -v &\n' >&"$QIN"
wait_for "[READY] desktop-shell theme=light lang=en size=800x600" "$STEP_TIMEOUT"
DS_PID="$(grep '\[OK\] desktop-shell: started' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$DS_PID" ] || fail "could not extract desktop-shell PID"
printf 'printf "dark\\n" > /run/user/0/theme.conf.tmp && mv /run/user/0/theme.conf.tmp /run/user/0/theme.conf\n' >&"$QIN"
wait_for "[OK] desktop-shell: live-sync" "$STEP_TIMEOUT"
printf 'printf "light\\n" > /run/user/0/theme.conf.tmp && mv /run/user/0/theme.conf.tmp /run/user/0/theme.conf\n' >&"$QIN"
wait_for "[OK] desktop-shell: live-sync" "$STEP_TIMEOUT"
echo "[PASS] desktop-shell inotify live-sync verified"

# 3. Launch /bin/settings in Light Home mode (live non-sandboxed mode inside BrisaOS) and verify screendump.
printf 'settings --theme light --lang en --page home --width 760 --height 540 --no-anim -v &\n' >&"$QIN"
wait_for "[READY] settings theme=light lang=en page=home size=760x540" "$STEP_TIMEOUT"
wait_for "sandbox=0" "$STEP_TIMEOUT"
sleep 0.4
screendump "$DUMP_LIGHT"
verify_settings_ppm "$DUMP_LIGHT" "light"

# 4. Open Ctrl+K SearchPalette, filter by "acento", and jump to Personalization.
type_keys ctrl-k
sleep 0.25
type_keys a c e n t o
sleep 0.35
screendump "$DUMP_SEARCH"
verify_ppm_diff "$DUMP_LIGHT" "$DUMP_SEARCH" 3000 "Ctrl+K universal search overlay"

type_keys ret
sleep 0.4
screendump "$DUMP_JUMP"
verify_ppm_diff "$DUMP_LIGHT" "$DUMP_JUMP" 4000 "Search jump to PersonalizationPage"

# 5. Clean exit via Alt+F4.
type_keys alt-f4
wait_for "[OK] settings: exiting (rc=0)" "$STEP_TIMEOUT"
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"
echo "[PASS] Alt+F4 clean exit verified"

# 6. Launch /bin/settings in Dark Spanish Time & Language mode and verify screendump.
printf 'settings --theme dark --lang es --page time_lang --width 760 --height 540 --no-anim -v &\n' >&"$QIN"
wait_for "[READY] settings theme=dark lang=es page=time_lang size=760x540" "$STEP_TIMEOUT"
sleep 0.4
screendump "$DUMP_DARK"
verify_settings_ppm "$DUMP_DARK" "dark"
verify_ppm_diff "$DUMP_LIGHT" "$DUMP_DARK" 150000 "Light vs Dark theme transition"

type_keys alt-f4
wait_for "[OK] settings: exiting (rc=0)" "$STEP_TIMEOUT"
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"

printf 'kill %s\n' "$DS_PID" >&"$QIN"
wait_for "[OK] desktop-shell: exiting" "$STEP_TIMEOUT"
printf 'kill %s\n' "$COMP_PID" >&"$QIN"
wait_for "[OK] compositor: exiting" "$STEP_TIMEOUT"
printf 'echo comp_stopped\n' >&"$QIN"
wait_for "comp_stopped" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Brisa Settings test passed."
