# Compositor & Window System

This document covers WinLinux's Wayland compositor (roadmap Phase 8, milestone `v0.9`). Per [ADR 0013](decisions/0013-client-protocol.md), the compositor is implemented in C++17 on top of `libwayland-server` while reusing the Phase 7 DRM/KMS, `evdev` input, keymap, cursor, and `gfx::Canvas` layers ([`docs/12-graphics.md`](12-graphics.md)). Per [ADR 0012](decisions/0012-gpu-acceleration.md), the display output path sits behind a backend-agnostic interface so a Mesa EGL/GLES2 GPU backend (`8.14`) can be added alongside the software backend without changing client code.

---

## Overview

| Component | Installed as / Output | Source | Purpose |
| :--- | :--- | :--- | :--- |
| Wayland dependencies | `build/wayland/` (`libwayland-server.a`, `libwayland-client.a`, `libffi.a`, `wayland-scanner`, `wayland-protocols`) | [`scripts/build-wayland.sh`](../scripts/build-wayland.sh) | Pinned, SHA-256-verified static `musl` Wayland libraries and host protocol scanner |
| Output interface | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/output.hpp`](../src/compositor/output.hpp), [`output.cpp`](../src/compositor/output.cpp) | Backend-agnostic render/present/damage seam (`comp::Output`) + in-memory `HeadlessOutput` |
| Region algebra | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/region.hpp`](../src/compositor/region.hpp), [`region.cpp`](../src/compositor/region.cpp) | Bounded disjoint 2D rectangle regions (`comp::Region`) for damage tracking, opaque culling, and `wl_region` |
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

- **Frame lifecycle:** `begin_frame()`, `clear()`, `fill_rect()`, `blit_texture()`, `draw_cursor()`, and `present(damage, damage_count, &flip_pending)`.
- **Client buffer textures (`8.3`):** opaque `comp::SurfaceTexture` handles created/updated by `upload_shm(existing, pixels, w, h, stride, format, damage)` and freed by `destroy_texture()`. Software backends back these with `comp::SoftTexture` (shared between `DrmOutput` and `HeadlessOutput`). When Mesa EGL/GLES2 lands in `8.14`, the GPU backend uploads SHM pixels into GL textures (`glTexImage2D`/`glTexSubImage2D`) and adds `import_dmabuf()` returning the exact same `SurfaceTexture` handle without changing `wl_surface` state or compositing logic.
- **Asynchronous events:** `drm_fd()`, `handle_page_flip()`, `hotplug_fd()`, and `handle_hotplug()`.
- **Cursor attachment:** `attach_cursor()` / `detach_cursor()` let DRM backends activate the hardware cursor plane while headless or fallback backends render in software.

Two backends are implemented:

1. **`comp::DrmOutput` (`src/compositor/drm_output.cpp`):** opens `/dev/dri/card0`, initializes a double-buffered `drm_swapchain`, renders frames onto the off-screen back buffer with `gfx::Canvas` and `SoftTexture`, submits non-blocking vblank flips via `drm_swapchain_flip_async()` / `drm_swapchain_handle_flip_event()` ([`src/gfx/drm.c`](../src/gfx/drm.c)), and handles DRM hotplug mode resizes.
2. **`comp::HeadlessOutput` (`src/compositor/output.cpp`):** double-buffered in-memory software output used by host unit tests without requiring `/dev/dri/card0`.

---

## Compositor Core Architecture (8.2)

[`src/compositor/compositor.hpp`](../src/compositor/compositor.hpp) and [`src/compositor/compositor.cpp`](../src/compositor/compositor.cpp) run a single `epoll`-backed `wl_event_loop` owned by `wl_display`:

- **Unix socket & client lifecycle:** binds the Wayland listening socket (`wl_display_add_socket_auto()` → `wayland-0`, or `-s SOCKET`), ignores `SIGPIPE`, tracks connecting clients via `wl_display_add_client_created_listener()` (`wl_client_get_credentials()`), and cleans up per-client resources via `wl_client_add_destroy_listener()` so an abruptly disconnecting or crashing client never disrupts the compositor.
- **Event-loop sources:** multiplexes Wayland client sockets, the DRM vblank event fd, the DRM hotplug netlink fd, every open `/dev/input/event*` fd (dynamically synchronized on input hotplug), `SIGINT`/`SIGTERM` via `wl_event_loop_add_signal()`, and optional duration timers via `wl_event_loop_add_timer()`. When idle (`dirty_ == false` and no flip pending), the loop blocks in `epoll_wait` using ~0% CPU.
- **Core Wayland globals:**
  - `wl_compositor` (v4): creates `wl_surface` and `wl_region` resources with double-buffered state and clean lifetime tracking.
  - `wl_shm` (v2, via `wl_display_init_shm()`): advertises `WL_SHM_FORMAT_ARGB8888` and `WL_SHM_FORMAT_XRGB8888` and manages `wl_shm_pool` (`mmap`/`mremap`) and `wl_buffer` creation.
  - `wl_output` (v4): advertises the active output's connector name (`Virtual-1`), physical dimensions, active mode (`width`, `height`, `refresh_mHz`), scale (`1`), and broadcasts updated `mode` + `done` events to bound clients on hotplug resize.
- **Input & cursor:** drains normalized `gfx_input` events, moves `gfx::Cursor` (updating the DRM hardware cursor plane directly without a full-screen repaint when active, or marking the output dirty for software cursor redraw), and supports `Ctrl+Alt+Backspace` as an emergency exit shortcut.

---

## Shared-Memory Client Buffers (`wl_shm`, 8.3)

Clients share pixel buffers over anonymous shared memory (`memfd_create` or unlinked files under `/dev/shm` / `$XDG_RUNTIME_DIR`) via `wl_shm`:

- **Pixel formats & blending:**
  - `WL_SHM_FORMAT_ARGB8888`: premultiplied alpha per the Wayland specification, composited with clamped Porter-Duff source-over (`out_c = min(255, src_c + round(dst_c * (255 - src_a) / 255))`), matching future GLES2 `GL_ONE, GL_ONE_MINUS_SRC_ALPHA` in `8.14`.
  - `WL_SHM_FORMAT_XRGB8888`: opaque; the unused top byte is normalized to `0xFF` on upload and blitted via fast row copies.
- **Double-buffered `wl_surface` state:**
  - `wl_surface.attach(buffer, dx, dy)` stages the pending buffer and watches its resource destroy signal so premature `wl_buffer.destroy` before `commit()` cannot leave a dangling pointer. Replacing a pending buffer before `commit()` does not release the replaced buffer. Attaching `NULL` and committing unmaps the surface and frees its `SurfaceTexture`.
  - `wl_surface.damage` and `wl_surface.damage_buffer` accumulate overflow-safe (`int64_t`) pending bounding boxes (safely clamping `INT32_MAX` rects). On same-size/same-format re-commits with explicit damage, only the damaged sub-rectangle is uploaded.
  - `wl_surface.set_buffer_scale` and `wl_surface.set_buffer_transform` validate arguments (`WL_SURFACE_ERROR_INVALID_SCALE` / `WL_SURFACE_ERROR_INVALID_TRANSFORM`) and verify buffer dimensions are divisible by the committed scale (`WL_SURFACE_ERROR_INVALID_SIZE`).
  - `wl_surface.commit()` uploads the SHM pixels into the backend-owned `SurfaceTexture` and immediately sends `wl_buffer.release`, allowing single- or double-buffered clients to reuse or destroy buffers and pools (and resize pools via `wl_shm_pool.resize()`) without stalling or affecting displayed contents.
  - `wl_surface.frame(callback)` is double-buffered: callbacks move from pending to committed on `commit()`, snapshot into an in-flight list when `render_frame()` presents, and fire with a `CLOCK_MONOTONIC` millisecond timestamp when the frame's vblank flip completes (`on_drm_readable()` on DRM, immediately on `HeadlessOutput`).
- **Crash & protocol safety:**
  - Strides `< width * 4` for 32-bit formats post `WL_SHM_ERROR_INVALID_STRIDE` (closing the `stride >= width` gap in `libwayland-server`), and dimensions are bounded (`MAX_SURFACE_DIM = 8192`, `MAX_SURFACE_PIXELS = 32 Mi`).
  - Every SHM pixel read during upload is bracketed with `wl_shm_buffer_begin_access()` / `wl_shm_buffer_end_access()`. If a client truncates its backing file, `libwayland-server`'s `SIGBUS` handler substitutes a zero page and posts `WL_SHM_ERROR_INVALID_FD` to disconnect the offending client without crashing the compositor.
  - GPU buffer sharing (`zwp_linux_dmabuf_v1`) is deferred to `8.14` alongside the Mesa EGL/GLES2 backend ([ADR 0012](decisions/0012-gpu-acceleration.md), [ADR 0013](decisions/0013-client-protocol.md)) and plugs into the same `SurfaceTexture` seam in `Compositor::import_surface_buffer()`.

---

## Composition, Alpha Blending, and Damage Tracking (8.4)

`Compositor::render_frame()` composites mapped surfaces in stacking order while repainting only regions that actually changed:

- **Disjoint 2D regions (`src/compositor/region.hpp`, `region.cpp`):** `comp::Region` maintains up to 64 pairwise-disjoint rectangles with overflow-safe coordinate clamping (`±2^29`), edge coalescing, conservative overflow fallback for damage regions (never dropping changed pixels), and non-conservative subtraction for `wl_region` / opaque / input regions (never inventing opacity). `wl_region.add` / `subtract` and double-buffered `wl_surface.set_opaque_region` / `set_input_region` copy region rectangles so clients can safely destroy `wl_region` objects before `commit()`.
- **Double-buffered damage tracking (buffer age = 2):** on startup and output resize, both swapchain buffers are marked for one initial full repaint (`full_repaint_remaining_ = 2`). Thereafter, each frame tracks `pending_damage_` (current scene changes) and `prev_damage_` (the previous frame's scene changes), repainting only `repaint = pending_damage_ ∪ prev_damage_` onto the current back buffer so both front and back buffers remain bit-exact without reading back scanout memory (compatible with the future GPU backend in `8.14`). Repaint damage rectangles are forwarded to `output_.present(rects, count, &flip_pending)`.
- **Stacking order and opaque occlusion culling:** mapped surfaces are stored bottom-to-top in `surfaces_` (with `raise`, `lower`, and `move` helpers damaging affected rectangles). Before painting, a top-to-bottom visibility pass intersects the remaining visible `repaint` region with each surface to build per-surface clipped damage rects (`render_clip`) and subtracts opaque areas (`XRGB8888` full bounds, or committed `wl_surface.set_opaque_region` for `ARGB8888`). The bottom-to-top paint pass then draws only unoccluded backdrop slices, skips fully occluded or untouched surfaces completely, blends visible `ARGB8888` slices with premultiplied Porter-Duff source-over, and draws the software cursor clipped strictly to `repaint` (preventing alpha double-blending of the cursor's drop shadow).
- **Demand-driven ~0% idle CPU:** when `pending_damage_` is empty, the software cursor has not moved, and no `wl_surface.frame` callbacks are pending, `dirty_` remains `false`, zero frames are rendered, and the `epoll`-backed `wl_event_loop` sleeps indefinitely (~0% CPU measured in QEMU via `/proc/<pid>/stat` with active mapped clients).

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
- `-v`: log client connect/disconnect events, SHM commits, and completed vblank-synced frames.

---

## Testing

- **Host DRM unit tests (`tests/test_gfx.c`, `make unit-test`):** covers `drm_swapchain_flip_async()` and `drm_swapchain_handle_flip_event()` over a pipe with synthetic `DRM_EVENT_FLIP_COMPLETE` records.
- **Host compositor unit tests (`tests/test_compositor.cpp`, `make unit-test`):** exercises `comp::Region` algebra (disjoint union, 4-way hole subtraction, edge coalescing, `INT32_MAX` clamping, overflow bounds) and `comp::Compositor` with `comp::HeadlessOutput` and forked real `libwayland-client` processes over a temporary `$XDG_RUNTIME_DIR` Unix socket: socket creation/unlinking, custom socket names, `wl_compositor`/`wl_output`/`wl_shm` binding, double-buffered `attach`/`commit`/`frame` semantics, opaque `XRGB8888` X-byte normalization, premultiplied `ARGB8888` alpha blending over both opaque surfaces and backdrop, partial `damage_buffer` updates and `INT32_MAX` damage clamping, double-buffered (buffer age 2) partial repaint tracking, opaque occlusion culling (`XRGB8888` and `wl_surface.set_opaque_region`), z-order stacking (`raise`/`lower`/`move`), clipped software cursor rendering without drop-shadow double-blending, idle zero-frame quiescence, `wl_shm_pool.resize()`, buffer/pool destruction persistence, `attach(NULL)` unmapping, premature pending-buffer destruction, protocol error rejection (`stride < width * 4`, invalid scale), `SIGBUS` resilience on truncated SHM fds, concurrent clients including abrupt crashes, live output resize broadcasting `wl_output.mode`, and synthetic pointer/keyboard input redraws.
- **Headless QEMU compositor test (`scripts/test-compositor.sh`, `make test`):** boots QEMU with `-display none -vga virtio` and an initramfs overlay containing [`tests/test_wl_client.c`](../tests/test_wl_client.c); verifies `$XDG_RUNTIME_DIR=/run/user/0`, runs `/bin/compositor -m 800x600 -P sw -v -t 0`, connects real static `libwayland-client` processes using `memfd_create` + `wl_shm` (including `--crash` abrupt disconnect after SHM commit), runs two concurrent SHM clients (opaque `XRGB8888` + 50% premultiplied `ARGB8888`), injects real PS/2 mouse motion and verifies exact composited surface pixels, alpha blending, cursor position, incremental partial damage (`dmg < 10000 px`), ~0% idle CPU usage and zero idle flips over 2 seconds via `/proc/<pid>/stat`, and surface removal after client termination via QEMU `screendump`, verifies clean `SIGTERM` shutdown and socket unlinking, and verifies `-P auto` activates the hardware cursor plane on `virtio-gpu`.
- **Boot & environment tests (`scripts/boot-test.sh`, `scripts/test-env.sh`):** verify `XDG_RUNTIME_DIR=/run/user/0` (`0700`) and `/bin/compositor` presence.
