# Compositor & Window System

This document covers WinLinux's Wayland compositor (roadmap Phase 8, milestone `v0.9`). Per [ADR 0013](decisions/0013-client-protocol.md), the compositor is implemented in C++17 on top of `libwayland-server` while reusing the Phase 7 DRM/KMS, `evdev` input, keymap, cursor, and `gfx::Canvas` layers ([`docs/12-graphics.md`](12-graphics.md)). Per [ADR 0012](decisions/0012-gpu-acceleration.md), the display output path sits behind a backend-agnostic interface so a Mesa EGL/GLES2 GPU backend (`8.14`) can be added alongside the software backend without changing client code.

---

## Overview

| Component | Installed as / Output | Source | Purpose |
| :--- | :--- | :--- | :--- |
| Wayland dependencies | `build/wayland/` (`libwayland-server.a`, `libwayland-client.a`, `libffi.a`, `wayland-scanner`, `wayland-protocols`) | [`scripts/build-wayland.sh`](../scripts/build-wayland.sh) | Pinned, SHA-256-verified static `musl` Wayland libraries and host protocol scanner |
| Output interface | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/output.hpp`](../src/compositor/output.hpp), [`output.cpp`](../src/compositor/output.cpp) | Backend-agnostic render/present/damage seam (`comp::Output`) + in-memory `HeadlessOutput` |
| DRM/KMS output backend | linked into `/bin/compositor` | [`src/compositor/drm_output.hpp`](../src/compositor/drm_output.hpp), [`drm_output.cpp`](../src/compositor/drm_output.cpp) | Software `gfx::Canvas` backend over `drm_device`, double-buffered swapchain, async vblank flips, hotplug resize, HW/SW cursor |
| Compositor core | `/bin/compositor` | [`src/compositor/compositor.hpp`](../src/compositor/compositor.hpp), [`compositor.cpp`](../src/compositor/compositor.cpp), [`main.cpp`](../src/compositor/main.cpp) | `wl_display` Unix socket, `wl_event_loop` multiplexing DRM/input/clients/signals, client lifecycle tracking, core Wayland globals |

---

## Wayland Build Dependencies (`scripts/build-wayland.sh`)

[`scripts/build-wayland.sh`](../scripts/build-wayland.sh) downloads, SHA-256-verifies, and caches three upstream MIT-licensed packages into `build/wayland/` without requiring `meson` or `ninja` on the build host:

- **`libffi 3.8.2`:** built statically with `musl-gcc` (`--disable-shared --enable-static`) into `build/wayland/lib/libffi.a`.
- **`wayland 1.26.0`:**
  - Compiles host `build/wayland/bin/wayland-scanner` with `gcc` and `libexpat1-dev` (`-lexpat`) and generates the core protocol headers (`wayland-server-protocol.h`, `wayland-client-protocol.h`) and `wayland-protocol.c` from `protocol/wayland.xml`.
  - Compiles the `libwayland-server` and `libwayland-client` C sources directly with `musl-gcc` into static archives `build/wayland/lib/libwayland-server.a` and `build/wayland/lib/libwayland-client.a`.
- **`wayland-protocols 1.50`:** staged as XML protocol definitions under `build/wayland/share/wayland-protocols/` (for `xdg-shell` and extensions in subsequent tasks).

GitHub Actions CI ([`.github/workflows/ci.yml`](../.github/workflows/ci.yml)) installs `libexpat1-dev` and caches `~/.cache/winlinux-wayland` and `build/wayland` keyed on `scripts/build-wayland.sh`.

### Measured Footprint

- Static `/bin/compositor` (linking `libwayland-server`, `libffi`, DRM/KMS, `evdev` input + keymap, `gfx::Canvas`, `gfx::Cursor`, and static `musl` with `-Wl,--gc-sections`): **~203 KiB** unstripped (**~171 KiB** stripped).
- Static Wayland test client (`test_wl_client` linking `libwayland-client` + `libffi`): **~140 KiB** unstripped.

---

## Runtime Directory (`$XDG_RUNTIME_DIR`)

Wayland clients locate the compositor socket at `$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY` (default `wayland-0`). Until user sessions arrive in Phase 12 (`12.1`):

- [`init/init.c`](../init/init.c) creates `/run/user` (`0755`) and `/run/user/0` (`0700`) on the `/run` `tmpfs` at boot and exports `XDG_RUNTIME_DIR=/run/user/0` to all child processes.
- `comp::ensure_runtime_dir()` in [`src/compositor/compositor.cpp`](../src/compositor/compositor.cpp) validates `$XDG_RUNTIME_DIR` on startup (creating `/run/user/0` with mode `0700` and setting `XDG_RUNTIME_DIR` if unset).

---

## Output Backend Seam (ADR 0012)

[`src/compositor/output.hpp`](../src/compositor/output.hpp) defines `comp::OutputBackend` and the `comp::Output` handle so the compositor core never touches scanout memory or assumes CPU-mapped framebuffers:

- **Frame lifecycle:** `begin_frame()`, `clear()`, `fill_rect()`, `draw_cursor()`, and `present(damage, damage_count, &flip_pending)`.
- **Asynchronous events:** `drm_fd()`, `handle_page_flip()`, `hotplug_fd()`, and `handle_hotplug()`.
- **Cursor attachment:** `attach_cursor()` / `detach_cursor()` let DRM backends activate the hardware cursor plane while headless or fallback backends render in software.

Two backends are implemented in `8.2`:

1. **`comp::DrmOutput` (`src/compositor/drm_output.cpp`):** opens `/dev/dri/card0`, initializes a double-buffered `drm_swapchain`, renders frames onto the off-screen back buffer with `gfx::Canvas`, submits non-blocking vblank flips via `drm_swapchain_flip_async()` / `drm_swapchain_handle_flip_event()` ([`src/gfx/drm.c`](../src/gfx/drm.c)), and handles DRM hotplug mode resizes.
2. **`comp::HeadlessOutput` (`src/compositor/output.cpp`):** double-buffered in-memory software output used by host unit tests without requiring `/dev/dri/card0`.

---

## Compositor Core Architecture (8.2)

[`src/compositor/compositor.hpp`](../src/compositor/compositor.hpp) and [`src/compositor/compositor.cpp`](../src/compositor/compositor.cpp) run a single `epoll`-backed `wl_event_loop` owned by `wl_display`:

- **Unix socket & client lifecycle:** binds the Wayland listening socket (`wl_display_add_socket_auto()` → `wayland-0`, or `-s SOCKET`), ignores `SIGPIPE`, tracks connecting clients via `wl_display_add_client_created_listener()` (`wl_client_get_credentials()`), and cleans up per-client resources via `wl_client_add_destroy_listener()` so an abruptly disconnecting or crashing client never disrupts the compositor.
- **Event-loop sources:** multiplexes Wayland client sockets, the DRM vblank event fd, the DRM hotplug netlink fd, every open `/dev/input/event*` fd (dynamically synchronized on input hotplug), `SIGINT`/`SIGTERM` via `wl_event_loop_add_signal()`, and optional duration timers via `wl_event_loop_add_timer()`. When idle (`dirty_ == false` and no flip pending), the loop blocks in `epoll_wait` using ~0% CPU.
- **Core Wayland globals:**
  - `wl_compositor` (v4): creates `wl_surface` and `wl_region` resources with clean lifetime tracking (buffer attachment and compositing arrive in `8.3`–`8.4`).
  - `wl_output` (v4): advertises the active output's connector name (`Virtual-1`), physical dimensions, active mode (`width`, `height`, `refresh_mHz`), scale (`1`), and broadcasts updated `mode` + `done` events to bound clients on hotplug resize.
- **Input & cursor:** drains normalized `gfx_input` events, moves `gfx::Cursor` (updating the DRM hardware cursor plane directly without a full-screen repaint when active, or marking the output dirty for software cursor redraw), and supports `Ctrl+Alt+Backspace` as an emergency exit shortcut.

### CLI (`/bin/compositor`)

```bash
compositor [-d /dev/dri/card0] [-m WxH[@HZ]] [-P auto|sw|hw] [-k KEYMAP] [-s SOCKET] [-t SECONDS] [-v]
```

- `-d DEV`: DRM device path (default `/dev/dri/card0`).
- `-m WxH[@HZ]`: override native/preferred resolution.
- `-P auto|sw|hw`: cursor presentation mode (`auto` prefers the DRM hardware cursor plane with software fallback).
- `-k KEYMAP`: keymap name or path (default `/etc/keymap`).
- `-s SOCKET`: Wayland Unix socket name under `$XDG_RUNTIME_DIR` (default `wayland-0`).
- `-t SECONDS`: exit cleanly after `SECONDS` (`0` runs until `SIGINT`, `SIGTERM`, or `Ctrl+Alt+Backspace`).
- `-v`: log client connect/disconnect events and completed vblank-synced frames.

---

## Testing

- **Host DRM unit tests (`tests/test_gfx.c`, `make unit-test`):** covers `drm_swapchain_flip_async()` and `drm_swapchain_handle_flip_event()` over a pipe with synthetic `DRM_EVENT_FLIP_COMPLETE` records.
- **Host compositor unit tests (`tests/test_compositor.cpp`, `make unit-test`):** exercises `comp::Compositor` with `comp::HeadlessOutput` and forked real `libwayland-client` processes over a temporary `$XDG_RUNTIME_DIR` Unix socket: socket creation/unlinking, custom socket names, `wl_compositor` + `wl_output` binding, `wl_surface`/`wl_region`/frame callback handling, concurrent clients including abrupt client crashes, live output resize broadcasting `wl_output.mode`, and synthetic pointer/keyboard input redraws.
- **Headless QEMU compositor test (`scripts/test-compositor.sh`, `make test`):** boots QEMU with `-display none -vga virtio` and an initramfs overlay containing [`tests/test_wl_client.c`](../tests/test_wl_client.c); verifies `$XDG_RUNTIME_DIR=/run/user/0`, runs `/bin/compositor -m 800x600 -P sw -v -t 0`, connects real static `libwayland-client` processes (including `--crash` abrupt disconnect), injects real PS/2 mouse motion and verifies the moved cursor and `#121c2e` backdrop via QEMU `screendump`, verifies clean `SIGTERM` shutdown and socket unlinking, and verifies `-P auto` activates the hardware cursor plane on `virtio-gpu`.
- **Boot & environment tests (`scripts/boot-test.sh`, `scripts/test-env.sh`):** verify `XDG_RUNTIME_DIR=/run/user/0` (`0700`) and `/bin/compositor` presence.
