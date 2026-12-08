#!/usr/bin/env bash
# Headless QEMU screenshot regression test suite for the UI widget gallery (roadmap 9.10, ADR 0017).
# Captures /bin/ui-gallery in Light and Dark themes at 100% (800x600) and 200% HiDPI (1600x1200)
# scale, plus High Contrast + Spanish localization with modal Dialog, and compares them against
# committed lossless PNG reference images under tests/screenshots/.
#
# Run with UPDATE_SCREENSHOT_REFS=1 (or `make update-screenshots`) to refresh references.
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/screenshot-harness.sh
source "$SCRIPT_DIR/screenshot-harness.sh"

start_compositor() {
    local mode=$1
    local scale=$2
    ss_send "compositor -m ${mode} -S ${scale} -B sw -P sw -v -t 0 &"
    ss_wait_for "[OK] compositor: listening on wayland-0"
    ss_wait_for "[FRAME] flips=1"
    COMP_PID="$(grep '\[OK\] compositor: listening' "$SS_LOG" | tail -n 1 | grep -o 'pid=[0-9]\+' | cut -d= -f2)"
    [ -n "$COMP_PID" ] || ss_fail "could not extract compositor PID for ${mode}@${scale}"
    # Park the software cursor at the very bottom-right edge so it never obscures widgets.
    ss_mon "mouse_move 398 298"
    sleep 0.2
}

stop_compositor() {
    ss_send "kill ${COMP_PID}"
    ss_wait_for "[OK] compositor: exiting"
    sleep 0.2
    ss_send "echo comp_stopped"
    ss_wait_for "comp_stopped"
    ss_wait_for "winlinux> "
}

capture_gallery() {
    local name=$1
    local expected_ready=$2
    shift 2
    ss_send "ui-gallery $* &"
    ss_wait_for "$expected_ready"
    sleep 0.2
    ss_capture_and_compare "$name" 2 0.1
    ss_mon "sendkey alt-f4"
    ss_wait_for "[OK] ui-gallery: exiting"
    ss_wait_for "[COMP] client disconnected"
    ss_send "echo gallery_done"
    ss_wait_for "gallery_done"
    ss_wait_for "winlinux> "
}

ss_init "ui-gallery"
ss_vm_start

# 1. 100% scale (800x600 physical -> 800x600 logical, 800x568 maximized client area)
start_compositor "800x600" "100%"

capture_gallery "ui_gallery_light_100" \
    "[READY] ui-gallery theme=light lang=en size=800x568 phys=800x568 scale=100%" \
    --theme light --lang en --maximized --no-anim -v

capture_gallery "ui_gallery_dark_100" \
    "[READY] ui-gallery theme=dark lang=en size=800x568 phys=800x568 scale=100%" \
    --theme dark --lang en --maximized --no-anim -v

capture_gallery "ui_gallery_hc_es_dialog" \
    "[READY] ui-gallery theme=hc lang=es size=800x568 phys=800x568 scale=100%" \
    --theme hc --lang es --maximized --show-dialog --no-anim -v

stop_compositor

# 2. 200% HiDPI scale (1600x1200 physical -> 800x600 logical, 1600x1136 maximized client buffer)
start_compositor "1600x1200" "200%"

capture_gallery "ui_gallery_light_200" \
    "[READY] ui-gallery theme=light lang=en size=800x568 phys=1600x1136 scale=200%" \
    --theme light --lang en --maximized --no-anim -v

capture_gallery "ui_gallery_dark_200" \
    "[READY] ui-gallery theme=dark lang=en size=800x568 phys=1600x1136 scale=200%" \
    --theme dark --lang en --maximized --no-anim -v

stop_compositor

ss_vm_poweroff
ss_finish
