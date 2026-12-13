#!/usr/bin/env bash
# Headless QEMU integration test for Brisa Notepad (roadmap 11.4):
# Verifies /bin/editor in Light & Dark Spanish themes via QEMU screendump, real PS/2 keyboard
# input (Ctrl+F Find bar, live typing, Alt+F4 unsaved-changes veto modal, Ctrl+S atomic save),
# Explorer F4 Edit handoff via /usr/share/apps/editor.app, and clean Alt+F4 exit.
set -u

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
LOG="$BUILD_DIR/test-editor.log"
DUMP_LIGHT="$BUILD_DIR/test-editor-light.ppm"
DUMP_FIND="$BUILD_DIR/test-editor-find.ppm"
DUMP_DARK="$BUILD_DIR/test-editor-dark.ppm"
DUMP_UNSAVED="$BUILD_DIR/test-editor-unsaved.ppm"
BOOT_TIMEOUT=180
STEP_TIMEOUT=30

fail() {
    echo "[FAIL] $1 (serial log: $LOG)"
    exit 1
}

if [ ! -x "$BUILD_DIR/apps/text-editor/editor" ]; then
    echo "[SKIP] build/apps/text-editor/editor not present (external brisa-apps/text-editor repo not found)"
    exit 0
fi

rm -f "$DUMP_LIGHT" "$DUMP_FIND" "$DUMP_DARK" "$DUMP_UNSAVED"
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
    rm -f "$DUMP_LIGHT" "$DUMP_FIND" "$DUMP_DARK" "$DUMP_UNSAVED"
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

verify_editor_ppm() {
    local ppm=$1 mode=$2
    python3 - "$ppm" "$mode" <<'EOF' || fail "editor screendump check failed ($mode)"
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
    assert avg > 175.0, f"light: expected bright editor surface, got avg_luma={avg:.1f}"
else:
    assert avg < 95.0, f"dark: expected dark editor surface, got avg_luma={avg:.1f}"
assert glyph_hits > 100, f"{mode}: expected visible editor glyphs/chrome, got glyph_hits={glyph_hits}"
print(f"[PASS] editor {mode} screendump verified ({w}x{h}: avg_luma={avg:.1f}, glyphs={glyph_hits})")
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
echo "[PASS] booted BrisaOS for editor test"

check_command "ls /bin/editor" "/bin/editor"
check_command "cat /usr/share/apps/editor.app" "org.brisa.editor"
check_command "ls /usr/share/editor/locale/es.lang" "/usr/share/editor/locale/es.lang"

# 1. Start compositor at 800x600 software mode.
printf 'compositor -m 800x600 -B sw -P sw -v -t 0 &\n' >&"$QIN"
wait_for "[OK] compositor: listening on wayland-0" "$STEP_TIMEOUT"
wait_for "[FRAME] flips=1" "$STEP_TIMEOUT"
COMP_PID="$(grep '\[OK\] compositor: listening' "$LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
[ -n "$COMP_PID" ] || fail "could not extract compositor PID"
mon_cmds "mouse_move 398 298"

# 2. Launch /bin/editor in Light mode on /etc/fstab (non-sandboxed inside BrisaOS) and verify screendump.
printf 'editor --theme light --lang en --width 760 --height 540 -v /etc/fstab &\n' >&"$QIN"
wait_for "[READY] editor theme=light lang=en tabs=1 size=760x540" "$STEP_TIMEOUT"
wait_for "sandbox=0" "$STEP_TIMEOUT"
sleep 0.4
screendump "$DUMP_LIGHT"
verify_editor_ppm "$DUMP_LIGHT" "light"

# 3. Open Ctrl+F Find bar and search for "proc" inside /etc/fstab.
type_keys ctrl-f
sleep 0.25
type_keys p r o c
sleep 0.35
screendump "$DUMP_FIND"
verify_ppm_diff "$DUMP_LIGHT" "$DUMP_FIND" 1500 "Ctrl+F Find bar and match highlight"

type_keys esc
sleep 0.2
type_keys alt-f4
wait_for "[OK] editor: exiting (rc=0)" "$STEP_TIMEOUT"
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"
echo "[PASS] Light mode, Ctrl+F, and Alt+F4 clean exit verified"

# 4. Launch /bin/editor in Dark Spanish mode on /tmp/edtest.txt, edit, test unsaved veto, save & exit.
check_command "echo hello > /tmp/edtest.txt && echo ok_prep" "ok_prep"
printf 'editor --theme dark --lang es --width 760 --height 540 -v /tmp/edtest.txt &\n' >&"$QIN"
wait_for "[READY] editor theme=dark lang=es tabs=1 size=760x540" "$STEP_TIMEOUT"
sleep 0.4
screendump "$DUMP_DARK"
verify_editor_ppm "$DUMP_DARK" "dark"
verify_ppm_diff "$DUMP_LIGHT" "$DUMP_DARK" 150000 "Light vs Dark theme transition"

# Type a second line ("brisa") -> dirty buffer -> Alt+F4 triggers UnsavedDialog instead of quitting.
type_keys end ret b r i s a
sleep 0.3
type_keys alt-f4
sleep 0.35
screendump "$DUMP_UNSAVED"
verify_ppm_diff "$DUMP_DARK" "$DUMP_UNSAVED" 2500 "Unsaved changes modal veto on Alt+F4"

# Cancel unsaved modal with Esc, save with Ctrl+S, then exit cleanly with Alt+F4.
type_keys esc
sleep 0.25
type_keys ctrl-s
sleep 0.3
type_keys alt-f4
wait_for "[OK] editor: exiting (rc=0)" "$STEP_TIMEOUT"
wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"

printf '\n' >&"$QIN"
wait_for "brisa> " "$STEP_TIMEOUT"
check_command "cat /tmp/edtest.txt" "brisa"
echo "[PASS] Dark Spanish mode, typing, unsaved veto, and Ctrl+S atomic save verified"

# 5. Verify Explorer F4 Edit launches /bin/editor via /usr/share/apps/editor.app (when explorer is installed).
if [ -x "$BUILD_DIR/apps/explorer/explorer" ]; then
    check_command "mkdir -p /tmp/f4dir && echo from_explorer > /tmp/f4dir/demo.txt && echo ok_f4" "ok_f4"
    printf 'explorer --single --theme light --width 760 --height 540 --no-anim -v /tmp/f4dir &\n' >&"$QIN"
    wait_for "[READY] explorer theme=light lang=en size=760x540" "$STEP_TIMEOUT"
    sleep 0.3
    type_keys down
    sleep 0.2
    type_keys f4
    wait_for "[READY] editor " "$STEP_TIMEOUT"
    sleep 0.3
    type_keys alt-f4
    wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"
    sleep 0.2
    type_keys alt-f4
    wait_for "[OK] explorer: exiting" "$STEP_TIMEOUT"
    wait_for "[COMP] client disconnected" "$STEP_TIMEOUT"
    echo "[PASS] Explorer F4 Edit handoff to /bin/editor verified"
fi

printf 'kill %s\n' "$COMP_PID" >&"$QIN"
wait_for "[OK] compositor: exiting" "$STEP_TIMEOUT"
printf 'echo comp_stopped\n' >&"$QIN"
wait_for "comp_stopped" "$STEP_TIMEOUT"
wait_for "brisa> " "$STEP_TIMEOUT"

printf 'poweroff\n' >&"$QIN"
wait_for "reboot: Power down" "$STEP_TIMEOUT"
echo "Text editor test passed."
