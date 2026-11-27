# 0011: Keyboard layout mapping for evdev input

- **Status:** Accepted
- **Date:** 2026-11-27
- **Roadmap task:** 7.8

## Context

Task 7.8 reads keyboard, mouse, and touchpad events directly from Linux `evdev` (`/dev/input/event*`) for the graphics stack and future compositor. Raw `evdev` reports physical hardware keycodes (`KEY_A`, `KEY_SEMICOLON`, `KEY_APOSTROPHE`), which must be mapped to modifiers, dead-key compositions, and UTF-8 characters according to the active keyboard layout.

Constraints:

- WinLinux already ships console keyboard layouts (`us`, `es`, `latam`) under `/usr/share/keymaps/*.map` and the system default in `/etc/keymap` (Phase 5.5).
- Minimal RAM, disk, and initramfs footprint (`initramfs.cpio.gz` is ~6.3 MiB; root disk partition is 94 MiB).
- Static `musl-gcc` builds without adding extra CI build tools (`meson`/`ninja`) unless strictly required now.
- Phase 8.1 will evaluate adopting Wayland, whose `wl_keyboard.keymap` event sends XKB keymaps to third-party Wayland clients.

## Options considered

1. **Own keymap engine reusing `/usr/share/keymaps/*.map` and `/etc/keymap`.**
   *Pros:* zero new dependencies or build tools; ~250 lines of C; immediately consistent with `/etc/keymap` and the `us`, `es`, and `latam` layouts already shipped in Phase 5.5; supports Shift, Caps Lock (including Latin-1 letters such as `ñ`/`Ñ` and `ç`/`Ç`), AltGr, Ctrl, Super, Num Lock, and full dead-key composition (`dead_acute`, `dead_grave`, `dead_circumflex`, `dead_tilde`, `dead_diaeresis`, `dead_cedilla`).
   *Cons:* supports only the `.map` layouts shipped under `/usr/share/keymaps/` rather than all XKB layouts/variants. If Phase 8.1 adopts Wayland, `libxkbcommon` will be evaluated when `wl_keyboard.keymap` negotiation is actually needed.
2. **`libxkbcommon` + `xkeyboard-config` now.**
   *Pros:* full XKB layout database, Compose sequences, and direct Wayland `wl_keyboard.keymap` compatibility.
   *Cons:* adds `libxkbcommon` (requiring `meson` + `ninja` in CI) plus `xkeyboard-config` layout data (~4–5 MiB uncompressed unless manually trimmed) before a Wayland compositor exists.

## Decision

Implement **our own minimal keymap engine** (`src/gfx/keymap.c`) reusing `/usr/share/keymaps/*.map` and `/etc/keymap` (option 1), behind a clean normalized event API (`struct gfx_input_event`).

## Consequences

- Zero new external dependencies, zero extra CI tools, and zero extra data files in the initramfs.
- Text consoles (`loadkeys`) and graphical applications (`src/gfx/input.c`) share a single source of truth for keyboard layouts (`/etc/keymap` and `/usr/share/keymaps/*.map`).
- Because graphical callers consume normalized `struct gfx_input_event` records (keycode, modifier mask, Unicode codepoint, UTF-8 string), swapping or wrapping `libxkbcommon` in Phase 8 (if Wayland is accepted in 8.1) stays localized to the input layer.
