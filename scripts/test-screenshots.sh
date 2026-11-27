#!/usr/bin/env bash
# Headless QEMU screenshot regression test suite (roadmap 7.12).
# Boots QEMU once with virtio-gpu, captures screendumps of graphical scenes, and compares
# them against committed lossless PNG reference images under tests/screenshots/.
#
# Run with UPDATE_SCREENSHOT_REFS=1 (or `make update-screenshots`) to refresh references.
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=scripts/screenshot-harness.sh
source "$SCRIPT_DIR/screenshot-harness.sh"

ss_init "screenshots"
ss_vm_start

# 1. DRM/KMS solid fill at 800x600 (exact color match).
ss_send "drmtest -m 800x600 -c 1e64c8 -t 0"
ss_wait_for "mode=800x600@"
ss_wait_for "color=#1e64c8"
sleep 0.3
ss_capture_and_compare "drm_solid_800x600" 0 0.0
ss_send_ctrl_c
ss_wait_for "winlinux> "

# 2. Graphics demo initial frame: rounded window, FreeType/HarfBuzz text, taskbar, SW cursor.
ss_send "gfxdemo -m 800x600 -P sw -x 400 -y 300 -v -t 0"
ss_wait_for "[FRAME] flips=1 pos=400,300 win=220,282 btn=0"
ss_capture_and_compare "gfxdemo_initial" 2 0.1

# 3. Graphics demo after real PS/2 mouse motion + left button press: window follows pointer and highlights.
ss_mon "mouse_move 110 -70"
ss_wait_for "pos=510,230 win=330,212"
ss_mon "mouse_button 1"
ss_wait_for "pos=510,230 win=330,212 btn=1"
ss_capture_and_compare "gfxdemo_moved_clicked" 2 0.1

# Clean exit via keyboard Esc and clean VM shutdown.
ss_mon "mouse_button 0" "sendkey esc"
ss_wait_for "[OK] gfxdemo: exiting"
ss_wait_for "winlinux> "

ss_vm_poweroff
ss_finish
