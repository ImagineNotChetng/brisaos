# 0020: Live synchronization between Settings, `desktop-shell`, and `compositor`

- **Status:** Accepted
- **Date:** 2026-12-12
- **Roadmap task:** 11.3 (Brisa Settings Stage 5.1)

## Context

Brisa Settings (`/bin/settings`) already persists preferences atomically to `~/.config/brisa/settings.conf`, mirrors runtime-focused files into `$XDG_RUNTIME_DIR/` (`theme.conf`, `wallpaper.conf`, `desktop-pins.conf`, `display.conf`, `input.conf`, `brisa-settings.conf`), and updates `/etc/keymap` and `/etc/brisa-auth.conf`. Currently, `desktop-shell` and `compositor` only read these inputs on startup, so theme/wallpaper/pin/accent/language/DND/auth changes and runtime display scale/position, keymap, or key-repeat updates require restarting services.

Constraints:
- **Zero idle CPU / low RAM:** no periodic polling loops in `desktop-shell` or `compositor`.
- **Reuses existing BrisaOS IPC conventions:** `netd` (`/run/net/ctl`) and `desktop-shell` (`notify.sock`) already use simple line-oriented non-blocking Unix domain sockets registered in `epoll`/`poll`.
- **Host sandbox isolation:** when running on WSLg/Linux (`--sandbox`), Settings writes only into its sandbox directory and must not mutate host daemons.

## Options considered

### Part A — `desktop-shell` config reload
1. **Option A1 (`inotify` directory watch on `$XDG_RUNTIME_DIR` + `/etc/brisa-auth.conf`):**
   Register a single non-blocking `inotify_init1(IN_NONBLOCK | IN_CLOEXEC)` fd in `ui::EventLoop::add_fd()` watching `$XDG_RUNTIME_DIR` (`IN_MOVED_TO | IN_CLOSE_WRITE` for `theme.conf`, `wallpaper.conf`, `desktop-pins.conf`, `display.conf`, `brisa-settings.conf`) and `/etc` (or `/etc/brisa-auth.conf`). Reuses existing atomic write-temp + `rename` persistence with 0% idle CPU and zero PID guessing.
2. **Option A2 (`SIGUSR1` reload signals):**
   Require Settings to locate the `desktop-shell` PID and signal it. Fragile across restarts and sandboxes.

### Part B — `compositor` runtime requests (output scale/position, keymap, key repeat)
1. **Option B1 (Non-blocking Unix control socket `$XDG_RUNTIME_DIR/compositor-ctl.sock` + `Compositor::set_keymap`):**
   `Compositor` listens on `$XDG_RUNTIME_DIR/compositor-ctl.sock` via `wl_event_loop_add_fd()` (zero polling) accepting bounded single-line commands (`SET_OUTPUT_SCALE <id|name> <pct>`, `SET_OUTPUT_POS <id|name> <x> <y>`, `SET_KEYMAP <name>`, `SET_REPEAT <rate> <delay>`, `GET_STATE`), calling existing `set_output_scale`, `set_output_position`, `set_key_repeat`, and a new `set_keymap` helper that reloads `gfx_keymap_load()` and sends updated XKB memfds to active `wl_keyboard` resources. Easy to drive from both `/bin/settings` and shell/QEMU integration tests.
2. **Option B2 (Wayland protocol extension on `zbrisa_shell_v1` / `zwlr_output_management_v1`):**
   Adds XML/header regeneration across client/server and forces a Wayland connection for non-GUI scripts/tests.
3. **Option B3 (`inotify`-only in compositor):**
   Cannot return structured validation errors/acknowledgements or synchronize output topology moves atomically without extra state parsing.

## Decision

Adopt **Option A1** (`inotify` watch on `$XDG_RUNTIME_DIR` integrated into `desktop-shell`'s `ui::EventLoop`) paired with **Option B1** (`$XDG_RUNTIME_DIR/compositor-ctl.sock` text control socket integrated into `compositor`'s `wl_event_loop`, matching `notify.sock` and `/run/net/ctl`) plus a surgical `Compositor::set_keymap()` method.

## Consequences

- `desktop-shell` updates theme, accent, wallpaper/mode, desktop/taskbar pins, Quick Settings DND/brightness/theme state, display locale (`en`/`es`), and lock/login auth credentials immediately on atomic config changes with ~0% idle CPU.
- `compositor` applies runtime output HiDPI scales, output positions, keymaps (pushed to bound Wayland keyboards), and key repeat rates dynamically without restarting active client sessions.
- Both live-sync paths are isolated behind `$XDG_RUNTIME_DIR` and verified headless in QEMU (`scripts/test-settings.sh`) and host unit tests (`tests/`).
- Can be superseded later by a Phase 12.2/12.3 unified system config/IPC bus without changing Settings page UI.
