#!/usr/bin/env bash
# Reusable headless QEMU screenshot test harness library (roadmap 7.12).
# Source this file from screenshot test scripts, then call:
#   ss_init <suite_name>
#   ss_vm_start [extra_qemu_args...]
#   ss_send / ss_wait_for / ss_mon / ss_capture_and_compare
#   ss_vm_poweroff
#   ss_finish
#
# Set UPDATE_SCREENSHOT_REFS=1 to record/update PNG references under tests/screenshots/.

SS_PROJECT_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SS_BUILD_DIR="$SS_PROJECT_ROOT/build"
SS_REF_DIR="$SS_PROJECT_ROOT/tests/screenshots"
SS_OUT_DIR="$SS_BUILD_DIR/screenshots"
SS_COMPARE="$SS_PROJECT_ROOT/scripts/screenshot-compare.py"
SS_UPDATE="${UPDATE_SCREENSHOT_REFS:-0}"
SS_BOOT_TIMEOUT=180
SS_STEP_TIMEOUT=30

SS_LOG=""
SS_VM_PID=""
SS_BUF=""
SS_PASSED=0
SS_FAILED=0

ss_init() {
    local suite="${1:-screenshots}"
    SS_LOG="$SS_BUILD_DIR/test-${suite}.log"
    mkdir -p "$SS_BUILD_DIR" "$SS_OUT_DIR" "$SS_REF_DIR"
    : > "$SS_LOG"
    SS_BUF=""
    SS_PASSED=0
    SS_FAILED=0
}

ss_fail() {
    echo "[FAIL] $1 (serial log: $SS_LOG)" >&2
    exit 1
}

ss_cleanup() {
    if [ -n "${SS_VM_PID:-}" ]; then
        kill "$SS_VM_PID" 2>/dev/null || true
        wait "$SS_VM_PID" 2>/dev/null || true
        SS_VM_PID=""
    fi
    rm -f "$SS_OUT_DIR"/*.tmp.ppm 2>/dev/null || true
}

ss_vm_start() {
    local accel_args=()
    if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
        accel_args=(-enable-kvm)
    fi

    local kernel_append="${SS_KERNEL_APPEND:-console=ttyS0 nogfx}"
    coproc SS_QEMU {
        exec qemu-system-x86_64 "${accel_args[@]}" -m 512M \
            -kernel "$SS_BUILD_DIR/bzImage" -initrd "$SS_BUILD_DIR/initramfs.cpio.gz" \
            -display none -vga virtio -serial mon:stdio \
            -append "$kernel_append" "$@" 2>&1
    }
    SS_VM_PID=$SS_QEMU_PID
    exec {SS_QOUT}<&"${SS_QEMU[0]}" {SS_QIN}>&"${SS_QEMU[1]}"
    trap ss_cleanup EXIT

    ss_wait_for "winlinux> " "$SS_BOOT_TIMEOUT"
    echo "[PASS] booted to shell prompt with virtio-gpu"
}

ss_wait_for() {
    local pattern=$1
    local timeout="${2:-$SS_STEP_TIMEOUT}"
    local deadline=$((SECONDS + timeout))
    local chunk rc

    while [[ $SS_BUF != *"$pattern"* ]]; do
        [[ $SS_BUF == *"Kernel panic"* ]] && ss_fail "kernel panic"
        (( SECONDS >= deadline )) && ss_fail "timed out waiting for '$pattern'"
        chunk=""
        IFS= read -r -t 1 -N 4096 chunk <&"$SS_QOUT"
        rc=$?
        SS_BUF+=$chunk
        printf '%s' "$chunk" >> "$SS_LOG"
        (( rc == 1 )) && [[ -z $chunk && $SS_BUF != *"$pattern"* ]] && ss_fail "QEMU exited while waiting for '$pattern'"
    done
    SS_BUF=${SS_BUF#*"$pattern"}
}

ss_send() {
    printf '%s\n' "$1" >&"$SS_QIN"
}

ss_send_ctrl_c() {
    printf '\003' >&"$SS_QIN"
}

ss_mon() {
    printf '\001c' >&"$SS_QIN"
    ss_wait_for "(qemu)" "$SS_STEP_TIMEOUT"
    local cmd
    for cmd in "$@"; do
        printf '%s\n' "$cmd" >&"$SS_QIN"
        ss_wait_for "(qemu)" "$SS_STEP_TIMEOUT"
    done
    printf '\001c' >&"$SS_QIN"
}

ss_screendump() {
    local path=$1
    rm -f "$path"
    ss_mon "screendump $path"
    local _
    for _ in $(seq 30); do
        [ -s "$path" ] && return 0
        sleep 0.1
    done
    ss_fail "screendump did not produce $path"
}

# Captures a QEMU screendump and compares it to tests/screenshots/<name>.png.
# Usage: ss_capture_and_compare <name> [channel_tol] [max_diff_pct]
ss_capture_and_compare() {
    local name=$1
    local channel_tol="${2:-2}"
    local max_diff_pct="${3:-0.1}"
    local dump="$SS_OUT_DIR/${name}.tmp.ppm"
    local ref="$SS_REF_DIR/${name}.png"
    local actual_out="$SS_OUT_DIR/${name}.actual.png"
    local diff_out="$SS_OUT_DIR/${name}.diff.png"

    ss_screendump "$dump"

    local args=("$dump" "$ref" --name "$name" --channel-tol "$channel_tol" --max-diff-pct "$max_diff_pct" --actual-out "$actual_out" --diff-out "$diff_out")
    if [ "$SS_UPDATE" = "1" ]; then
        args+=(--update)
    fi

    if python3 "$SS_COMPARE" "${args[@]}"; then
        SS_PASSED=$((SS_PASSED + 1))
    else
        SS_FAILED=$((SS_FAILED + 1))
    fi
    rm -f "$dump"
}

ss_vm_poweroff() {
    ss_send "poweroff"
    ss_wait_for "reboot: Power down" "$SS_STEP_TIMEOUT"
}

ss_finish() {
    echo "Screenshot suite finished: ${SS_PASSED} passed, ${SS_FAILED} failed."
    if (( SS_FAILED > 0 )); then
        echo "[FAIL] Failure images saved in $SS_OUT_DIR (serial log: $SS_LOG)" >&2
        exit 1
    fi
}
