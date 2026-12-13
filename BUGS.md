# Known and Resolved Bugs

Bugs discovered during BrisaOS development and testing.

## BUG-001: Missing command in `PATH` returned exit code 126 instead of 127 when a `PATH` directory returned `EACCES`/`ENOTDIR`

- **Found in:** Phase 3 (`3.4`), `tests/test_shell_exec.c` (`test_exec_external_status`) on WSL
- **Symptom:** Running a non-existent command (`definitely_missing_brisa_cmd`) returned `126` (`[ERR] Permission denied`) instead of `127` (`[ERR] Command not found`).
- **Cause:** `check_executable()` in `src/shell/exec.c` treated `stat()` failures with `EACCES` or `ENOTDIR` during `PATH` traversal as if the target binary existed without execute permissions. On WSL, `PATH` contains Windows directories where `stat()` can return `EACCES`.
- **Fix:** Only treat `S_ISDIR` or `access(..., X_OK)` failure after a successful `stat()` (or `EACCES` on an explicit `/`-containing path) as exit code `126`; skip inaccessible/non-directory `PATH` entries so missing commands return `127`.
- **Status:** Fixed (`3.4`)

## BUG-002: Non-interactive `sh script.sh` stopped on `SIGTTOU` after running a child command

- **Found in:** Phase 3 (`3.10`), `scripts/boot-test.sh` inside QEMU
- **Symptom:** Running `sh /tmp/s.sh world` from the interactive shell printed `script_arg:world`, then hung permanently before returning to the `brisa> ` prompt.
- **Cause:** `sh_exec_pipeline_ex()` in `src/shell/exec.c` checked `isatty(STDIN_FILENO)` to decide whether to call `tcsetpgrp()`. When `sh script.sh` ran non-interactively on a TTY, it did not run `setup_shell_signals()` (so `SIGTTOU` remained `SIG_DFL`), yet `sh_exec_pipeline_ex()` saw `isatty(STDIN_FILENO) == 1`, handed the TTY foreground process group to its child (`echo`), and then got stopped with `SIGTTOU` when calling `tcsetpgrp()` to reclaim the TTY.
- **Fix:** Pass an explicit `job_control` flag into `sh_exec_pipeline_ex()` enabled only when the shell is running interactively with `setup_shell_signals()` active.
- **Status:** Fixed (`3.10`)

## BUG-003: GCC 13 `-fanalyzer` on CI (`ubuntu-24.04`) failed in `src/shell/lineedit.c` (`lb_insert`)

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, runs `45872169470`..`45875524483`) after Phase 3 (`3.9`)
- **Symptom:** `make check` failed with `[-Werror=analyzer-null-argument]` in `lb_insert()` (`memmove(lb->data + ...)`), even though GCC 15 locally in WSL passed.
- **Cause:** `sh_readline_fd()` ignored the return value of `lb_ensure(&lb, 64)` and `lb_ensure()` checked `needed <= lb->cap` without checking `lb->data != NULL`, allowing GCC 13's static analyzer to trace an unchecked OOM path with `lb.data == NULL` into `lb_insert()`.
- **Fix:** Check `lb_ensure(&lb, 64)` failure early in `sh_readline_fd()`, require `lb->data != NULL` in `lb_ensure()` fast path, and guard `!lb->data` in `lb_set()`, `lb_insert()`, and `lb_delete_range()`.
- **Status:** Fixed

## BUG-004: GCC 13 `-fanalyzer` on CI (`ubuntu-24.04`) reported `analyzer-file-leak` on `f != stdin` in `tail.c`

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, run `45876608202`)
- **Symptom:** `make check` failed with `[-Werror=analyzer-file-leak]` at `if (f != stdin) fclose(f);` in `src/utils/tail.c`.
- **Cause:** Because musl defines `stdin` as an external symbol (`extern FILE *const stdin`), GCC 13 `-fanalyzer` did not prove `fopen(...) != stdin` and assumed the `fclose(f)` branch could be skipped.
- **Fix:** Replaced `f == stdin ? stdin : fopen(...)` / `if (f != stdin)` in `tail.c`, `head.c`, `grep.c`, and `wc.c` with explicit `stdin` vs `fopen(...)` + unconditional `fclose(f)` branches.
- **Status:** Fixed

## BUG-005: GCC 13 `-fanalyzer` on CI flagged `analyzer-malloc-leak` across `assert()` in `tests/test_shell_lineedit.c`

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, run `45877288857`)
- **Symptom:** `make check` failed at `assert(line3 != NULL && strcmp(line3, "clear ") == 0);` reporting a leak of `saved_path` allocated via `strdup()` before the `assert()`.
- **Cause:** On musl (`assert()` invokes `__assert_fail()`), GCC 13's static analyzer traced the false branch of `assert()` before `free(saved_path)` was reached.
- **Fix:** Replaced heap `strdup()` in `tests/test_shell_lineedit.c` with a fixed stack buffer `saved_path[4096]`.
- **Status:** Fixed

## BUG-006: `scripts/boot-test.sh` timed out when `ttyS0`'s shell printed `brisa> ` before `init` logged `Started service 'ttyS0'`

- **Found in:** GitHub Actions CI (`ubuntu-24.04`, run `45867585405` in `3.1`) and locally in WSL (`task-493`)
- **Symptom:** `boot-test.sh` reported `[PASS] tty1..tty3 and ttyS0 services started` and then `[FAIL] timed out waiting for 'brisa> '`.
- **Cause:** Because `musl`-linked `/bin/sh` starts very quickly after `fork()`, the child `ttyS0` shell occasionally printed `brisa> ` before PID 1 logged `[INIT] Started service 'ttyS0'`. `wait_for "[INIT] Started service 'ttyS0'"` trimmed `BUF` past the match, consuming the already-printed `brisa> ` prompt and causing the subsequent `wait_for "brisa> "` to hang.
- **Fix:** Added `wait_for_pair()` in `scripts/boot-test.sh` to wait until both `[INIT] Started service 'ttyS0'` and `brisa> ` have appeared in either order and advance past whichever arrived last.
- **Status:** Fixed

## BUG-007: Interactive shell dropped non-ASCII (UTF-8) input such as `ñ`, `é` or `€`

- **Found in:** Phase 5 (`5.5`), `scripts/test-keymap.sh` inside QEMU
- **Symptom:** With the `es` keymap loaded, typing `echo ñé > /tmp/k` on tty1 wrote an empty line to `/tmp/k`: the redirection worked but the accented characters never reached the command line.
- **Cause:** `sh_readline_fd()` in `src/shell/lineedit.c` only inserted bytes in `0x20..0x7e`, so every byte of a multi-byte UTF-8 character was discarded. Cursor movement, Backspace and Delete also worked on single bytes, which would have split multi-byte characters.
- **Fix:** Accept bytes `>= 0x80`; Left/Right, Backspace and Delete move over a whole UTF-8 character (skipping continuation bytes), and `redraw_line()` counts characters instead of bytes when repositioning the cursor. Covered by `tests/test_shell_lineedit.c` and `scripts/test-keymap.sh`.
- **Status:** Fixed (`5.5`)

## BUG-008: `netctl up eth0` hung waiting for EOF because `dhcpc` inherited the accepted control socket

- **Found in:** Phase 6 (`6.6`), `scripts/boot-test.sh` inside QEMU
- **Symptom:** `netctl up eth0` printed `OK` and `netd` started `dhcpc`, which leased `10.0.2.15/24`, but `netctl up eth0` never exited back to the shell prompt.
- **Cause:** `handle_ctl_client()` in `src/net/netd.c` opened client connections with `accept()` (without `SOCK_CLOEXEC`) and called `refresh_interfaces()` → `start_dhcp()` → `fork()` + `execl("/sbin/dhcpc", ...)` while `cfd` was still open. Because `dhcpc` runs as a daemon, it kept the inherited `cfd` open across `exec`, preventing `netctl` from ever seeing EOF on the Unix socket.
- **Fix:** Accept control clients with `accept4(ctl_fd, NULL, NULL, SOCK_CLOEXEC)` so `cfd` closes automatically when `dhcpc` execs.
- **Status:** Fixed (`6.6`)

## BUG-009: Committing a cursor `wl_surface` before `wl_pointer.set_cursor` mapped it as a window and stranded keyboard focus

- **Found in:** Phase 8 (`8.11`), `tests/test_compositor.cpp` (`test_third_party_havoc_client`) running unmodified `havoc`
- **Symptom:** After `havoc` received `wl_pointer.enter` and committed its cursor `wl_surface` before calling `wl_pointer.set_cursor`, the compositor deactivated `havoc`'s `xdg_toplevel` and moved keyboard focus onto the cursor surface. Pressing `Alt+F4` then failed to send `xdg_toplevel.close` because `keyboard_focus_` pointed at the roleless cursor surface instead of `havoc`'s toplevel.
- **Cause:** `import_surface_buffer()` in `src/compositor/compositor.cpp` mapped any roleless `wl_surface` (legacy bare-surface compatibility for pre-XDG tests) and gave it keyboard focus. When `pointer_set_cursor()` subsequently marked the surface `is_cursor = true` and cleared `mapped`, it neither prevented roleless surfaces on XDG clients from mapping nor restored `keyboard_focus_`/`pointer_focus_`.
- **Fix:** In `import_surface_buffer()`, cache the SHM cursor sprite without mapping or stealing focus when a roleless `wl_surface` belongs to a client that already owns an `xdg_surface`; in `pointer_set_cursor()`, reject surfaces that already have an `xdg_surface` role (`WL_POINTER_ERROR_ROLE`) and restore keyboard/pointer focus if a legacy non-XDG surface was mapped before becoming a cursor.
- **Status:** Fixed (`8.11`)

## BUG-010: Closing an SSD window left its titlebar and 1 px border visible over the wallpaper

- **Found in:** Desktop session testing (apps launched from taskbar/shell and closed via titlebar `×` or `xdg_toplevel.close`)
- **Symptom:** After closing an SSD application (`ui-gallery`, `havoc`, etc.), the client content area was repainted with the desktop wallpaper, but the 32 px SSD titlebar (including the hovered red `×` close button) and the 1 px window border remained stranded on screen.
- **Cause:** Compliant clients destroy `xdg_toplevel` and `xdg_surface` before `wl_surface`. `on_xdg_toplevel_destroy()` and `on_xdg_surface_destroy()` in `src/compositor/xdg_wm.cpp` cleared `xdg_surface->toplevel` and `surface->xdg_surface` without calling `unmap_surface(surf)`. When `on_surface_resource_destroy()` subsequently ran `unmap_surface(surf)`, `has_ssd(surf)` returned `false` because the role pointers were already `nullptr`, so `window_frame_rect(surf)` only returned the client content rect and omitted the titlebar and 1 px border from damage.
- **Fix:** Call `unmap_surface(surf)` in `on_xdg_toplevel_destroy()` and `on_xdg_surface_destroy()` before clearing the role pointers, matching `on_xdg_popup_destroy()` and `on_layer_surface_destroy()`, so `window_frame_rect(surf)` includes the full SSD frame when queueing damage.
- **Status:** Fixed

## BUG-011: `gfxdemo` and `ui-gallery` screenshot references still contained pre-rename `"WinLinux"` strings

- **Found in:** Running `scripts/test-screenshots.sh` and `scripts/test-ui-gallery.sh` after commit `bd9f4d8` (`chore: rename the project from WinLinux to BrisaOS`)
- **Symptom:** The `gfxdemo_*.png` and `ui_gallery_*.png` reference comparisons failed (~0.32%–1.09% pixel diff) solely on the strings renamed from `"WinLinux"` to `"BrisaOS"` (`gfxdemo` taskbar badge/window title and `ui-gallery` titlebar, header, textbox sample text, and tree root label).
- **Cause:** Commit `bd9f4d8` updated the UI strings to `"BrisaOS"` without regenerating `tests/screenshots/*.png` via `make update-screenshots`.
- **Fix:** Regenerated and reviewed the screenshot reference PNGs with `make update-screenshots`.
- **Status:** Fixed

## BUG-012: bash 5.3 prompt `brisa> ` split by other console output

- **Found in:** Replacing the own shell with GNU bash (ADR 0019), `scripts/boot-test.sh`
- **Symptom:** The boot test timed out waiting for `brisa> ` on `ttyS0`: the serial log showed `br`, then `dhcpc`/`netd` messages, then `isa> `.
- **Cause:** Readline 8.3 (bundled with bash 5.3) draws the prompt and the edited line one character per `write()` on bash's unbuffered `stderr` (7 writes for `brisa> `). Messages that daemons and the kernel write to the same console could land between the characters.
- **Fix:** `scripts/patches/bash-stderr-linebuf.patch` makes bash's `stderr` line-buffered. Readline ends every redisplay with `fflush()`, so the prompt is one `write()` (checked by counting `syscw` in `/proc/<pid>/io` on a PTY).
- **Status:** Fixed

## BUG-013: Mouse cursor disappeared over `libui.a` windows on WSLg / standard Wayland compositors

- **Found in:** Host preview testing (`make run-app APP=settings` on WSLg/Weston)
- **Symptom:** Moving the mouse pointer over a `ui::App` window (`settings`, `explorer`, `ui-gallery`) hid the mouse cursor.
- **Cause:** `ui::App::on_pointer_enter()` in `src/ui/app.cpp` never called `wl_pointer_set_cursor()`. While BrisaOS's own compositor keeps a default arrow cursor until overridden, standard Wayland compositors (including Weston/WSLg) leave the pointer cursor hidden/undefined until the client attaches a cursor `wl_surface` in response to `wl_pointer.enter`.
- **Fix:** Lazily allocate a 24×24 premultiplied `WL_SHM_FORMAT_ARGB8888` arrow cursor `wl_surface` in `ui::App::ensure_default_cursor()`, bind it via `wl_pointer_set_cursor()` on `wl_pointer.enter`, and clean it up in `App::disconnect()`.
- **Status:** Fixed

## BUG-014: Partial repaints hide sibling/child controls when `PaintContext::push_clip()` returns `false`

- **Found in:** Hovering closed `ComboBox` controls inside `SettingCard` rows in Brisa Settings (`make run-app APP=settings`)
- **Symptom:** Moving the mouse pointer over a dropdown (`ComboBox`) inside a card triggered a partial damage repaint around the dropdown, causing the entire control to vanish into the card background.
- **Cause:** `PaintContext::push_clip()` in `src/ui/widget.cpp` pushed the old clip onto the stack, incremented `clip_depth_`, and overwrote `clip_logical_` and `canvas_.clip()` with an empty intersection *before* checking `!canvas_.clip().empty()`. Every caller skips `pop_clip()` when `push_clip()` returns `false`, so a disjoint sub-clip (such as a card's left-side text clip during a right-side control hover repaint) left the active logical and physical clips empty and skipped `paint_children(ctx)`.
- **Fix:** Check that both `clip_logical_.intersect(logical_rect)` and `canvas_.clip().intersect(to_phys_rect(logical_rect))` are non-empty before pushing onto the clip stack or mutating the active clip in `PaintContext::push_clip()`.
- **Status:** Fixed

## BUG-015: `scripts/test-explorer.sh` sends `F3` instead of `Ctrl+Shift+D` for split toggle

- **Found in:** Running `make test` during Brisa Notepad (11.4) verification with sibling `brisa-apps/explorer` (Stage 5) checked out
- **Symptom:** `scripts/test-explorer.sh` fails at step 3 (`AssertionError: F3 dual-to-single split toggle: expected >= 4000 changed pixels, got 0`).
- **Cause:** `brisa-apps/explorer` Stage 5.3 reassigned `F3` to Total Commander *View* and moved the dual/single split toggle to `Ctrl+Shift+D`, while `scripts/test-explorer.sh` on `main` still sends `f3` (a fix exists on unmerged local branch `test/explorer-commander-keys`).
- **Status:** Open
