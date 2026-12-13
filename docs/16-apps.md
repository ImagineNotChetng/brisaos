# Core Native Applications (`brisa-apps/*`)

BrisaOS Phase 11 core GUI applications live in companion repositories (`../brisa-apps/<app>` or `./apps/<app>`) and link statically with `musl-gcc` against `build/libui.a` and the Phase 7 graphics stack (`FreeType` + `HarfBuzz` + `PlutoSVG`). See [ADR 0017](decisions/0017-ui-toolkit.md) for the UI toolkit architecture.

[`scripts/build-apps.sh`](../scripts/build-apps.sh) discovers, compiles (`make build`), tests (`make test`), and installs (`make install`) each app into the initramfs/disk image (`/bin/*`, `/usr/share/apps/*.app`). [`scripts/run-app.sh`](../scripts/run-app.sh) incrementally builds and launches any app directly on host Wayland (`make run-app APP=<name>`) with automatic sandbox protection for file/system apps.

---

## Implemented Applications

| Roadmap | App | Binary & `.app` ID | Capabilities | Verification |
| :--- | :--- | :--- | :--- | :--- |
| **11.1** | Terminal | `/bin/terminal` (`bterm`, `org.brisa.terminal`) | VT100/xterm PTY emulator, tabs, scrollback, copy/paste | [`scripts/test-terminal.sh`](../scripts/test-terminal.sh) |
| **11.2** | File Explorer | `/bin/explorer` (`org.brisa.explorer`) | Dual-pane navigation, breadcrumbs, copy/move/delete/trash, MIME launch, removable drives | [`scripts/test-explorer.sh`](../scripts/test-explorer.sh) |
| **11.3** | Brisa Settings | `/bin/settings` (`org.brisa.settings`) | Modular `PageRegistry` (10 pages), `Ctrl+K` bilingual search, live previews, system/net/input/time/auth | [`scripts/test-settings.sh`](../scripts/test-settings.sh) |

---

## Brisa Settings (`/bin/settings`, 11.3)

Brisa Settings is the unified Windows 11-inspired Fluent control panel for BrisaOS:

- **Modular `PageRegistry` & `is_available()` gating:** Pages self-register (`home`, `system`, `display`, `network`, `devices`, `personalization`, `apps`, `time_lang`, `accessibility`, `lock`) so future Phase 12–15 subsystems (audio, ACPI power, accounts, updates, Wi-Fi/Bluetooth) integrate without rewriting the shell.
- **Universal `Ctrl+K` / `Ctrl+F` Search Palette:** Instant bilingual (`en`/`es`) search with Spanish accent-folding, technical synonyms, live setting values, and jump-to-widget highlight pulse.
- **Persistence & Host Safety (`ConfigStore`):** Stores settings atomically via temp file + `rename()` to `~/.config/brisa/settings.conf`, mirrors runtime-focused files (`theme.conf`, `wallpaper.conf`, `desktop-pins.conf`, `display.conf`, `input.conf`, `brisa-settings.conf`) into `$XDG_RUNTIME_DIR/`, and enables `--sandbox DIR` automatically when launched on a non-BrisaOS host (`make run-app APP=settings` provisions `build/app-sandbox-settings`).
- **Live Synchronization ([ADR 0020](decisions/0020-settings-live-sync.md)):**
  - `desktop-shell` runs `LiveConfigWatcher` (`inotify` in `ui::EventLoop`, ~0% idle CPU) to hot-reload theme, accent, wallpaper/mode, taskbar pins, brightness, language (`en`/`es`), Do Not Disturb, accessibility flags, user `.app` overrides, and `/etc/brisa-auth.conf`.
  - `compositor` serves `$XDG_RUNTIME_DIR/compositor-ctl.sock` (`SET_OUTPUT_SCALE`, `SET_OUTPUT_POS`, `SET_KEYMAP`, `SET_REPEAT`, `GET_STATE`), updating connected Wayland clients immediately.

### CLI Invocation

```bash
settings [--theme light|dark|hc] [--accent RRGGBB] [--lang en|es] [--page ID] \
         [--text-scale N] [--width N] [--height N] [--maximized] \
         [--sandbox DIR | --no-sandbox] [--no-anim] [-v]
```

### Verification

- **App unit & render tests (`make unit-test` via `scripts/build-apps.sh test`):** 15 C++ backend, UI kit, SearchPalette, HiDPI render, and Unix IPC test suites in `brisa-apps/settings/tests/test_settings.cpp`.
- **Headless QEMU integration & screenshot test (`scripts/test-settings.sh`, included in `make test`):** boots BrisaOS with `virtio-gpu`, confirms `/run/user/0/compositor-ctl.sock`, verifies `desktop-shell` `inotify` live reload on `theme.conf`, runs `/bin/settings` in Light (`sandbox=0`), drives `Ctrl+K` (`acento` → Personalization jump) via PS/2 keyboard + QEMU `screendump`, verifies Dark Spanish mode (`--page time_lang`), and confirms clean `Alt+F4` exit.
