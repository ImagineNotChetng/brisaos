# Compositor & Window System

This document covers BrisaOS's Wayland compositor (roadmap Phase 8, milestone `v0.9`). Per [ADR 0013](decisions/0013-client-protocol.md), the compositor is implemented in C++17 on top of `libwayland-server` while reusing the Phase 7 DRM/KMS, `evdev` input, keymap, cursor, and `gfx::Canvas` layers ([`docs/12-graphics.md`](12-graphics.md)). Per [ADR 0012](decisions/0012-gpu-acceleration.md) and [ADR 0016](decisions/0016-mesa-gpu-build.md), the display output path sits behind a backend-agnostic interface supporting both the Mesa EGL/GLES2 GBM GPU backend (`8.14`) and the `gfx::Canvas` software fallback without changing client code.

---

## Overview

| Component | Installed as / Output | Source | Purpose |
| :--- | :--- | :--- | :--- |
| Wayland dependencies | `build/wayland/` (`libwayland-server.a`, `libwayland-client.a`, `libffi.a`, `wayland-scanner`, `wayland-protocols`) | [`scripts/build-wayland.sh`](../scripts/build-wayland.sh) | Pinned, SHA-256-verified static `musl` Wayland libraries and host protocol scanner |
| Output interface | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/output.hpp`](../src/compositor/output.hpp), [`output.cpp`](../src/compositor/output.cpp) | Backend-agnostic render/present/damage seam (`comp::Output`) + in-memory `HeadlessOutput` |
| Region algebra | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/region.hpp`](../src/compositor/region.hpp), [`region.cpp`](../src/compositor/region.cpp) | Bounded disjoint 2D rectangle regions (`comp::Region`) for damage tracking, opaque culling, and `wl_region` |
| XKB keymap generator | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/xkb_keymap.hpp`](../src/compositor/xkb_keymap.hpp), [`xkb_keymap.cpp`](../src/compositor/xkb_keymap.cpp) | Generates XKB v1 text keymaps from `/usr/share/keymaps/*.map` into sealed `memfd`s for `wl_keyboard.keymap` |
| Window management & SSD | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/xdg_wm.cpp`](../src/compositor/xdg_wm.cpp), [`decoration.hpp`](../src/compositor/decoration.hpp), [`decoration.cpp`](../src/compositor/decoration.cpp) | `xdg-shell` (v6) toplevels, `zxdg_decoration_manager_v1` (ADR 0014 SSD default + CSD), interactive move/resize/maximize/minimize/close, Windows 11-style titlebars |
| Protocol bindings | `build/protocols/libwl_protocols.a` | [`scripts/gen-wayland-protocols.sh`](../scripts/gen-wayland-protocols.sh) | Generated C protocol headers & tables from staged `wayland-protocols` XMLs |
| DRM/KMS output backend | linked into `/bin/compositor` | [`src/compositor/drm_output.hpp`](../src/compositor/drm_output.hpp), [`drm_output.cpp`](../src/compositor/drm_output.cpp) | Software `gfx::Canvas` backend over `drm_device`, double-buffered swapchain, async vblank flips, hotplug resize, HW/SW cursor |
| Mesa / GBM / GLES2 build | `build/mesa/` → `/lib/{libEGL.so.1,libGLESv2.so.2,libgbm.so.1,libdrm.so.2,libgallium-25.0.0.so,gbm/dri_gbm.so}` | [`scripts/build-mesa.sh`](../scripts/build-mesa.sh) | Pinned Zig `musl` toolchain + shared `zlib`, `libdrm`, Mesa 25 `virgl` GBM/EGL/GLESv2 drivers |
| GPU output backend | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/gbm_output.hpp`](../src/compositor/gbm_output.hpp), [`gbm_output.cpp`](../src/compositor/gbm_output.cpp) | Dynamic `dlopen()` loader for Mesa GBM/EGL/GLES2, `GlRenderer` quads/alpha/partial damage, `gbm_surface` page-flipping, `dmabuf` import |
| Crash-restart keeper | linked into `/bin/compositor` (`-R`), `test_compositor` | [`src/compositor/respawn.hpp`](../src/compositor/respawn.hpp), [`respawn.cpp`](../src/compositor/respawn.cpp) | Holds the Wayland socket and restarts a crashed compositor instance with backoff (8.10) |
| VT session manager | linked into `/bin/compositor`, `test_compositor` | [`src/compositor/vt.hpp`](../src/compositor/vt.hpp), [`vt.cpp`](../src/compositor/vt.cpp) | Linux VT switching (`KD_GRAPHICS`, `K_OFF`, `VT_PROCESS`), `SIGUSR1`/`SIGUSR2` release/acquire, `Ctrl+Alt+F1..F6` (8.12) |
| Service configuration | `/etc/services.d/compositor.conf`, `/etc/services.d/tty1.conf` | [`etc/services.d/compositor.conf`](../etc/services.d/compositor.conf), [`tty1.conf`](../etc/services.d/tty1.conf) | Starts `/bin/compositor -R` on `tty1` when DRM graphics are available; falls back to `/bin/sh` (`nogfx` / headless) (8.12) |
| Compositor core | `/bin/compositor` | [`src/compositor/compositor.hpp`](../src/compositor/compositor.hpp), [`compositor.cpp`](../src/compositor/compositor.cpp), [`main.cpp`](../src/compositor/main.cpp) | `wl_display` Unix socket, `wl_event_loop` multiplexing DRM/input/clients/signals, client lifecycle tracking, core Wayland globals |

---

## Wayland Build Dependencies (`scripts/build-wayland.sh`)

[`scripts/build-wayland.sh`](../scripts/build-wayland.sh) downloads, SHA-256-verifies, and caches three upstream MIT-licensed packages into `build/wayland/` without requiring `meson` or `ninja` on the build host:

- **`libffi 3.8.2`:** built statically with `musl-gcc` (`--disable-shared --enable-static`) into `build/wayland/lib/libffi.a`.
- **`wayland 1.26.0`:**
  - Compiles host `build/wayland/bin/wayland-scanner` with `gcc` and `libexpat1-dev` (`-lexpat`) and generates the core protocol headers (`wayland-server-protocol.h`, `wayland-client-protocol.h`) and `wayland-protocol.c` from `protocol/wayland.xml`.
  - Compiles the `libwayland-server` and `libwayland-client` C sources directly with `musl-gcc` into static archives `build/wayland/lib/libwayland-server.a` and `build/wayland/lib/libwayland-client.a`.
- **`wayland-protocols 1.50`:** staged as XML protocol definitions under `build/wayland/share/wayland-protocols/` (for `xdg-shell` and extensions in subsequent tasks).

GitHub Actions CI ([`.github/workflows/ci.yml`](../.github/workflows/ci.yml)) installs `libexpat1-dev` and caches `~/.cache/brisa-wayland` and `build/wayland` keyed on `scripts/build-wayland.sh`.

### Measured Footprint

- Static `/bin/compositor` (linking `libwayland-server`, `libffi`, FreeType + HarfBuzz for SSD titlebar rendering, DRM/KMS, `evdev` input + keymap, `gfx::Canvas`, `gfx::Cursor`, and static `musl` with `-Wl,--gc-sections`): **~1.7 MiB** unstripped (**~1.5 MiB** stripped).
- Static third-party client `/bin/havoc` (linking `libwayland-client`, `libwayland-cursor`, `libxkbcommon`, `libffi`): **~584 KiB** unstripped/stripped.
- Static Wayland test client (`test_wl_client` linking `libwayland-client`, `libwl_protocols`, `libffi`): **~162 KiB** unstripped.

---

## Runtime Directory (`$XDG_RUNTIME_DIR`)

Wayland clients locate the compositor socket at `$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY` (default `wayland-0`). Until user sessions arrive in Phase 12 (`12.1`):

- [`init/init.c`](../init/init.c) creates `/run/user` (`0755`) and `/run/user/0` (`0700`) on the `/run` `tmpfs` at boot and exports `XDG_RUNTIME_DIR=/run/user/0` to all child processes.
- `comp::ensure_runtime_dir()` in [`src/compositor/compositor.cpp`](../src/compositor/compositor.cpp) validates `$XDG_RUNTIME_DIR` on startup (creating `/run/user/0` with mode `0700` and setting `XDG_RUNTIME_DIR` if unset).

---

## Output Backend Seam (ADR 0012)

[`src/compositor/output.hpp`](../src/compositor/output.hpp) defines `comp::OutputBackend` and the `comp::Output` handle so the compositor core never touches scanout memory or assumes CPU-mapped framebuffers:

- **Frame lifecycle:** `begin_frame()`, `clear()`, `fill_rect()`, `blit_texture()`, `draw_cursor()`, and `present(damage, damage_count, &flip_pending)`.
- **Client buffer textures (`8.3`, `8.14`):** opaque `comp::SurfaceTexture` handles created/updated by `upload_shm(existing, pixels, w, h, stride, format, damage)` and freed by `destroy_texture()`. Software backends back these with `comp::SoftTexture` (shared between `DrmOutput` and `HeadlessOutput`). The GPU backend (`8.14`) uploads SHM pixels into GL textures (`glTexImage2D`/`glTexSubImage2D`) and adds optional `import_dmabuf()` (`zwp_linux_dmabuf_v1` v3) returning the same `SurfaceTexture` handle without changing `wl_surface` state or compositing logic.
- **Asynchronous events & session suspend/resume:** `drm_fd()`, `handle_page_flip()`, `hotplug_fd()`, `handle_hotplug()`, `suspend()`, and `resume()` (releasing/re-acquiring DRM master and CRTC state across VT switches).
- **Cursor attachment:** `attach_cursor()` / `detach_cursor()` let DRM backends activate the hardware cursor plane while headless or fallback backends render in software.

Three backends are implemented:

1. **`comp::DrmOutput` (`src/compositor/drm_output.cpp`):** opens `/dev/dri/card0`, initializes a double-buffered `drm_swapchain`, renders frames onto the off-screen back buffer with `gfx::Canvas` and `SoftTexture`, submits non-blocking vblank flips via `drm_swapchain_flip_async()` / `drm_swapchain_handle_flip_event()` ([`src/gfx/drm.c`](../src/gfx/drm.c)), and handles DRM hotplug mode resizes.
2. **`comp::GbmOutput` (`src/compositor/gbm_output.cpp`):** opens DRM KMS + `gbm_device` over Mesa's `dri_gbm.so`, rejects host CPU software fallbacks without `virgl`, renders solids, XRGB/ARGB client textures, and scaled/partially damaged quads through OpenGL ES 2.0 (`GlRenderer`) onto per-CRTC `gbm_surface` EGL window surfaces with `EGL_BUFFER_AGE_EXT` damage tracking and non-blocking `drmModePageFlip` flips, and exposes `zwp_linux_dmabuf_v1` when `EGL_EXT_image_dma_buf_import` is present.
3. **`comp::HeadlessOutput` (`src/compositor/output.cpp`):** double-buffered in-memory software output used by host unit tests without requiring `/dev/dri/card0`.

---

## Compositor Core Architecture (8.2)

[`src/compositor/compositor.hpp`](../src/compositor/compositor.hpp) and [`src/compositor/compositor.cpp`](../src/compositor/compositor.cpp) run a single `epoll`-backed `wl_event_loop` owned by `wl_display`:

- **Unix socket & client lifecycle:** binds the Wayland listening socket (`wl_display_add_socket_auto()` → `wayland-0`, or `-s SOCKET`), ignores `SIGPIPE`, tracks connecting clients via `wl_display_add_client_created_listener()` (`wl_client_get_credentials()`), and cleans up per-client resources via `wl_client_add_destroy_listener()` so an abruptly disconnecting or crashing client never disrupts the compositor.
- **Event-loop sources:** multiplexes Wayland client sockets, the DRM vblank event fd, the DRM hotplug netlink fd, every open `/dev/input/event*` fd (dynamically synchronized on input hotplug), `SIGINT`/`SIGTERM` (plus `SIGUSR1`/`SIGUSR2` for VT release/acquire) via `wl_event_loop_add_signal()`, and optional duration timers via `wl_event_loop_add_timer()`. When idle (`dirty_ == false` and no flip pending), the loop blocks in `epoll_wait` using ~0% CPU.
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

---

## Input Routing, Focus, and Key Repeat (`wl_seat`, 8.5)

The compositor advertises `wl_seat` (v7, name `seat0`, capabilities `POINTER | KEYBOARD`) and routes `evdev` events to Wayland clients:

- **Pointer focus & hit-testing (`wl_pointer` v7):** walks mapped surfaces top-to-bottom honoring committed `wl_surface.set_input_region` (defaulting to the full surface bounds when `NULL`), sends `enter`/`leave`/`motion`/`button`/`axis_source`/`axis_discrete`/`axis` grouped with `wl_pointer.frame`, and holds an implicit pointer grab while any button is depressed so drags stay attached to the originating surface until all buttons are released.
- **Client cursor surfaces (`wl_pointer.set_cursor`):** validates the focused client and `enter` serial; `NULL` hides the cursor, while a `wl_surface` copies its pixels into a straight-alpha `gfx::CursorSprite` (applied to both the DRM hardware cursor plane and software cursor fallback) without mapping the cursor surface as a window. Leaving a surface or destroying the cursor surface restores the default arrow cursor.
- **Click-to-focus & keyboard focus (`wl_keyboard` v7):** newly mapped windows receive initial keyboard focus; left/button clicking another surface raises it to the top of the stacking order and transfers keyboard focus (`leave` on previous client, `enter` with currently pressed keys + `modifiers` on the new client). Clicking empty desktop clears keyboard focus, and unmapping/destroying the focused surface transfers focus to the next topmost mapped surface.
- **XKB keymap & modifiers (`src/compositor/xkb_keymap.{hpp,cpp}`):** per [ADR 0013](decisions/0013-client-protocol.md), the compositor generates a complete XKB v1 text keymap directly from the active BrisaOS `gfx_keymap` (`/usr/share/keymaps/*.map`) into a sealed anonymous `memfd` sent on `wl_keyboard.keymap` without linking `libxkbcommon`. Modifier state (`Shift`, `Control`, `Mod1`/Alt, `Mod4`/Super, `Mod5`/AltGr depressed; `Lock`/CapsLock and `Mod2`/NumLock locked) is synchronized via `wl_keyboard.modifiers`.
- **Key repeat:** filters out raw Linux evdev repeat events (`value == 2`) from `wl_keyboard.key` per the Wayland protocol, advertises repeat parameters via `wl_keyboard.repeat_info(rate, delay)` (default `25` keys/s, `400` ms delay, configurable via `-r RATE,DELAY` and `set_key_repeat()`), and runs a demand-driven `wl_event_source` repeat timer only while a repeatable key is held (disarmed when released or on focus change so idle CPU remains ~0%).

---

## Window Management & Decorations (`xdg-shell`, `xdg-decoration`, 8.6)

Per [ADR 0014](decisions/0014-window-decorations.md), the compositor implements `xdg_wm_base` (v6) and `zxdg_decoration_manager_v1` (v1) with **server-side decorations (SSD) by default** and full **client-side decoration (CSD)** support:

- **Decoration negotiation & rendering (`src/compositor/decoration.{hpp,cpp}`):** clients that bind `zxdg_decoration_manager_v1` receive `SERVER_SIDE` by default unless they explicitly request `CLIENT_SIDE`; clients that omit `xdg-decoration` (GTK, Firefox, custom-chrome native apps) stay in `CLIENT_SIDE` mode. SSD frames consist of a 32 px Windows 11-inspired titlebar (active/inactive tint, Inter title text via `gfx::Font`, vector Minimize `_`, Maximize/Restore `□`, and Close `×` buttons with hover highlights including `#c42b1c` close red) plus a 1 px active/inactive accent border. Each toplevel caches its titlebar as an opaque backend `SurfaceTexture` uploaded via `Output::upload_shm()` and re-rendered only when width, title, focus, maximized state, or hovered button changes — preserving damage tracking, opaque occlusion culling, and compatibility with the future GPU backend (`8.14`).
- **Interactive move & resize (`src/compositor/xdg_wm.cpp`):**
  - **Move:** dragging the SSD titlebar (automatically unmaximizing a maximized window), `Alt+Left` drag anywhere on an SSD or CSD window, or client-initiated `xdg_toplevel.move(seat, serial)` (validated against the active button serial).
  - **Resize:** dragging the 6 px outer SSD borders / 12 px corners, `Alt+Right` drag on any window, or client-initiated `xdg_toplevel.resize(seat, serial, edges)`. Enforces `set_min_size`/`set_max_size` constraints, sets `XDG_TOPLEVEL_STATE_RESIZING`, and anchors opposite edges (`LEFT`/`TOP` resizes adjust window origin on commit so the fixed edge stays stationary).
- **Window state & z-order:**
  - **Maximize / Unmaximize & Fullscreen / Unfullscreen:** saves and restores floating window geometry across maximize, snap, and fullscreen transitions; leaving fullscreen restores the maximized work-area or snapped geometry (keeping the saved floating geometry intact) when maximized or snapped, adjusts size for SSD titlebar height (hiding SSD while fullscreen), and sends `xdg_toplevel.configure` + `xdg_surface.configure`.
  - **Minimize / Restore:** hides minimized windows from composition and hit-testing, transfers focus to the next visible window, and restores on demand via `restore_surface_by_id()`.
  - **Close & keyboard shortcuts:** clicking the SSD Close button or pressing `Alt+F4` sends `xdg_toplevel.close`; `Alt+Tab` raises and activates the next visible window; clicking any window raises it to the top of the stacking order and updates `XDG_TOPLEVEL_STATE_ACTIVATED`.

---

## Multiple Monitors (8.7)

The compositor manages up to `MAX_OUTPUTS = 8` independent outputs simultaneously over a shared global coordinate space:

- **DRM multi-CRTC & shared-fd page flips (`src/gfx/drm.c`, `src/compositor/drm_output.{hpp,cpp}`):** `drm_open_all()` enumerates every connected DRM connector on `/dev/dri/card0`, assigns each a unique CRTC via a `used_crtc_mask`, and shares the single DRM file descriptor and hotplug netlink socket through `comp::DrmOutputManager`. `drm_swapchain_flip_async()` encodes the CRTC ID into the page-flip cookie and `drm_read_flip_events()` drains and routes `DRM_EVENT_FLIP_COMPLETE` records independently per output without `epoll` fd duplication.
- **Global arrangement & per-output modes:** outputs default to horizontal side-by-side placement (`+0+0`, `+W0+0`, ...) and can be configured independently at launch via repeatable `-o [NAME:]WxH[@HZ][+X+Y]` flags (parsed by `parse_output_mode_spec()`) or dynamically at runtime via `add_output()`, `remove_output()`, `set_output_position()`, and `notify_output_changed(output_id)`.
- **Wayland output reporting (`wl_output` v4 + `zxdg_output_manager_v1` v3):** each active monitor publishes its own `wl_output` global (exact per-monitor mode, refresh rate in mHz, connector name, and position) and `zxdg_output_v1` (`logical_position`, `logical_size`, `name`, `description`). Mapped surfaces automatically receive `wl_surface.enter` and `wl_surface.leave` as they cross monitor boundaries or as outputs are rearranged or removed.
- **Per-output compositing, cursor, and window placement:** each output keeps its own double-buffered damage tracker, swapchain flip state, and per-CRTC hardware/software cursor instance; windows spanning multiple monitors are composited simultaneously on every intersecting output at translated local coordinates. Pointer motion crosses shared monitor edges seamlessly and clamps to the union of active output rectangles (preventing cursor traps in non-rectangular/L-shaped arrangements). Maximizing or fullscreening a window targets the output with the largest overlap (or the explicit `wl_output` passed to `xdg_toplevel.set_fullscreen()`), and removing an output safely clamps the pointer and relocates stranded windows onto the remaining display.

---

## HiDPI & Per-Monitor Scaling (8.8)

Each output carries an independent scale factor stored in `1/120`ths (`scale_120`: `120` = 100%, `150` = 125%, `180` = 150%, `240` = 200%), configurable per monitor via `-S [NAME:]SCALE` (or dynamically at runtime via `set_output_scale()`):

- **Logical vs physical coordinate spaces:** global window placement, pointer coordinates, `xdg_toplevel` configure sizes, hit-testing, and `zxdg_output_v1.logical_size` operate in **logical** coordinates (`logical_dim = round(phys_dim * 120 / scale_120)`), while `wl_output.mode` continues to advertise the monitor's native physical resolution and `wl_output.scale` reports `ceil(scale_120 / 120)` (`1` for 100%, `2` for 125%–200%).
- **Fractional scaling (`wp_fractional_scale_manager_v1` v1) & viewports (`wp_viewporter` v1):**
  - `wp_fractional_scale_v1.preferred_scale(scale_120)` notifies each client surface of the highest scale among its entered outputs and updates dynamically as windows move between differently scaled monitors or when an output's scale changes at runtime.
  - `wp_viewport.set_source()` and `wp_viewport.set_destination()` are double-buffered on `wl_surface` with full protocol error checking (`bad_value`, `bad_size`, `out_of_buffer`, `no_surface`), allowing fractional-scale clients to submit exact native-resolution buffers (e.g. `240x150` buffer with `160x100` logical destination on a 150% monitor) alongside standard integer `wl_surface.set_buffer_scale()`.
- **Backend-agnostic scaled blitting (ADR 0012):** `OutputBackend::blit_texture_scaled(tex, src_rect, dst_rect, clip)` uses a zero-overhead 1:1 copy/blend fast path whenever buffer pixels match output physical pixels (including native 125%/150%/200% HiDPI buffers) and premultiplied-safe 24.8 fixed-point bilinear resampling when upscaling 1x clients onto HiDPI displays or downscaling HiDPI buffers onto 100% displays.
- **Crisp HiDPI chrome & cursors:** `DecorationRenderer` caches `gfx::Font` instances per scaled pixel height and rasterizes SSD titlebars, Inter title text, vector control icons, and window borders directly at each output's physical scale; per-output cursors scale their sprite and hotspot proportionally (up to `64x64`).

---

## Popups, Menus, and Tooltips (`xdg_positioner`, `xdg_popup`, 8.9)

[`src/compositor/xdg_wm.cpp`](../src/compositor/xdg_wm.cpp) implements full `xdg_positioner` and `xdg_popup` (v6) support for context menus, dropdowns, nested submenus, and tooltips:

- **Constrained geometry solver (`comp::solve_popup_geometry()`):** resolves `anchor_rect`, `anchor`, `gravity`, and `offset` in parent-window-geometry-local coordinates and constrains the popup against the logical work area of the parent toplevel's active monitor in `xdg-shell` precedence order: **1) `FLIP_X` / `FLIP_Y`** (reversing anchor and gravity if flipping clears the overflow), **2) `SLIDE_X` / `SLIDE_Y`** (sliding along the gravity axis and then opposite axis to keep the popup on screen), and **3) `RESIZE_X` / `RESIZE_Y`** (clamping oversized popups inside the monitor's logical bounds). Supports `xdg_popup.reposition(positioner, token)` (emitting `xdg_popup.repositioned(token)` + `xdg_popup.configure` + `xdg_surface.configure`) and reactive popups (`xdg_positioner.set_reactive`) when their parent window moves.
- **Stacking & parent lifecycle:** popups never receive SSD titlebars, always render stacked strictly above their parent toplevel or parent popup (even when the parent is raised), follow parent window movement, and cascade-dismiss top-to-bottom if their parent is minimized, unmapped, or destroyed.
- **Tooltips vs grabbed menus:**
  - **Ungrabbed popups (tooltips):** map cleanly above their parent without stealing keyboard focus (`wl_keyboard` stays on the active window).
  - **Explicit grabs (`xdg_popup.grab(seat, serial)`):** validate the input serial (`button`/`key`/`enter`) and nested parent-grab chain, route keyboard focus to the topmost grabbed popup while preserving owner-events pointer delivery inside the popup tree, enforce the topmost-popup destroy rule (`XDG_WM_BASE_ERROR_NOT_THE_TOPMOST_POPUP`), and dismiss the entire grab stack in strict reverse LIFO order (`xdg_popup.popup_done`) on an outside click or `Escape` key press, restoring keyboard focus to the parent window.

---

## Crash Safety (8.10)

### A crashing client never takes down the compositor

Every client is isolated behind its own `libwayland-server` connection, and all per-client state is released from resource destructors and `wl_client_add_destroy_listener()`:

- **Abrupt death (`SIGKILL`, `SIGSEGV`, ...):** the kernel closes the client socket, `libwayland-server` destroys the client's resources, and the compositor unmaps its windows and popups, cancels any popup grab, interactive move/resize grab, or key repeat tied to it, restores the default cursor if the client had set a cursor surface, drops pending frame callbacks, and moves keyboard focus to the next topmost window. `SIGPIPE` is ignored, so writing to a dead client never kills the compositor.
- **Malformed input:** garbage bytes, truncated messages, invalid objects, and bad SHM buffers end in a protocol error that disconnects only the offending client (see also the `SIGBUS` handling in 8.3).
- **Hung clients:** client sockets are non-blocking, so a client that stops reading never stalls the event loop. Once its outgoing buffer (socket buffer plus libwayland's 4 KiB ring) is full, further events are dropped and the client is marked as failed; its window stays on screen frozen and the client is disconnected as soon as it runs again.

### The compositor restarts on crash (`-R`)

`compositor -R` runs `comp::run_respawning()` ([`src/compositor/respawn.cpp`](../src/compositor/respawn.cpp)), a small keeper process that never touches DRM or input:

1. It prepares `$XDG_RUNTIME_DIR`, takes the libwayland lock file (`wayland-0.lock`, refusing to start if another compositor holds it), removes a stale socket left by a dead compositor, and binds and listens on `$XDG_RUNTIME_DIR/<socket>` (`-s SOCKET`, default `wayland-0`).
2. It forks the compositor instance, which serves the inherited socket through `wl_display_add_socket_fd()` (`CompositorConfig::use_listen_fd`). The instance gets `PR_SET_PDEATHSIG(SIGTERM)` so it never outlives the keeper.
3. If the instance dies from a signal, the keeper logs `[ERR] compositor: instance pid=N crashed (signal S: ...); restarting in D ms` and starts a new instance after `100 ms`, doubling (`200`, `400`, `800 ms`) while instances keep crashing within `10 s` of starting. After 5 such crashes in a row it gives up and exits `1`, leaving further restarts to the service supervisor (`init`, [`docs/07`](07-init-services.md)).
4. A normal instance exit (`-t`, `SIGTERM`, `Ctrl+Alt+Backspace`, or a startup error such as a missing DRM device) ends the keeper with the same exit code. `SIGTERM`/`SIGINT` sent to the keeper are forwarded to the instance; the keeper then unlinks the socket and lock file.

Because the listening socket stays open across a restart, clients that connect while the compositor is down are queued in the socket backlog and served by the next instance instead of failing with `ECONNREFUSED`/`ENOENT`. Without `-R`, a restarted compositor still starts cleanly: the kernel drops the dead process's DRM master and input file descriptors, and libwayland replaces the stale socket once the lock is free.

### What survives a compositor crash

- **Survives:** `init`, every other service, and the text consoles (`tty1`–`tty3`, `ttyS0`) run in their own sessions and are unaffected; the Wayland socket path (with `-R`); clients started after the crash.
- **Does not survive:** connections of running Wayland clients. The protocol has no reconnection, so they see the connection close (`wl_display_dispatch()` fails) and exit. Toolkits that can reconnect (planned for the BrisaOS toolkit in Phase 9) can reattach to the same socket. See [Init Service & Virtual Terminal Switching](#init-service--virtual-terminal-switching-812) for supervised startup on `tty1`.

---

---

## GPU Composition Backend (8.14, [ADR 0012](decisions/0012-gpu-acceleration.md), [ADR 0016](decisions/0016-mesa-gpu-build.md))

Per [ADR 0016](decisions/0016-mesa-gpu-build.md), Mesa requires dynamic module loading (`gbm/dri_gbm.so`), so `/bin/compositor` links dynamically against `musl` (`/lib/ld-musl-x86_64.so.1` + `-Wl,-rpath,/lib`) while still avoiding `libstdc++.so.6` (`-fno-exceptions -fno-rtti -nostdinc++`). [`scripts/build-mesa.sh`](../scripts/build-mesa.sh) compiles shared `zlib 1.4`, `libdrm 2.4.125`, and Mesa `25.0.0` (`-Dgallium-drivers=virgl`, LLVM disabled; hardware drivers `iris` and `radeonsi` are deferred to Phase 15.2) with a pinned `zig 0.14.1` `musl` C/C++ toolchain into `build/mesa/` and installs the `.so`s into `/lib/` in both the initramfs and ext4 root filesystem.

At runtime, [`src/compositor/gbm_output.cpp`](../src/compositor/gbm_output.cpp) loads `libgbm.so.1`, `libEGL.so.1`, `libGLESv2.so.2`, and `libdrm.so.2` via `dlopen()` (`comp::MesaApi` / `comp::GlDispatch`), binds `EGL_KHR_platform_gbm` on `GBM_FORMAT_XRGB8888`, verifies hardware/`virgl` acceleration, and hands `comp::Output` handles to `comp::Compositor`:

- **Fallback (`-B auto|gpu|sw`):** in default `-B auto` mode, if `dlopen()` finds no Mesa `.so`s or DRM reports a plain framebuffer without GL/`virgl` (such as plain `virtio-gpu` in QEMU), the compositor falls back cleanly to `comp::DrmOutput` (`backend=sw`). `-B gpu` requires Mesa GBM/EGL/GLES2 and exits non-zero if unavailable; `-B sw` forces `gfx::Canvas`.
- **DMABUF import:** when `EGL_EXT_image_dma_buf_import` is supported, [`src/compositor/compositor.cpp`](../src/compositor/compositor.cpp) advertises `zwp_linux_dmabuf_v1` (v3, `ARGB8888`/`XRGB8888`), validates planes/modifiers/strides, imports GPU client buffers into `EGLImageKHR` + `GL_TEXTURE_2D`, and releases previous `wl_buffer`s only after the next frame commits.

---

## Third-Party Wayland Clients (8.11, [ADR 0015](decisions/0015-third-party-wayland-client.md))

To validate standard Wayland protocol interoperability against real-world client code (rather than only in-tree test clients), BrisaOS packages the unmodified upstream terminal emulator **[`havoc`](https://github.com/ii8/havoc)** (`0.7.0-ae9d676b8a16`, MIT) at `/bin/havoc`, statically linked with `musl` alongside **`libxkbcommon`** (`1.13.2`, MIT) and **`libwayland-cursor`** (built from the pinned `wayland` archive in [`scripts/build-wayland.sh`](../scripts/build-wayland.sh)) via [`scripts/build-havoc.sh`](../scripts/build-havoc.sh).

- **Protocols exercised by unmodified `havoc`:** `wl_compositor`, `wl_shm` (`ARGB8888` via `/dev/shm`), `xdg-shell` (`xdg_wm_base`, `xdg_surface`, `xdg_toplevel`), `zxdg_decoration_manager_v1` (negotiates BrisaOS SSD chrome), `wp_viewporter`, `wp_fractional_scale_manager_v1` (native 150% HiDPI buffers), and `wl_seat` (`wl_pointer` with cursor surfaces + `wl_keyboard` with compositor-generated XKB keymaps parsed by `libxkbcommon`).
- **Roleless cursor surfaces (`BUG-009`):** `havoc` (like many Wayland clients) commits its cursor `wl_surface` immediately before calling `wl_pointer.set_cursor`. When a `wl_client` already owns an `xdg_surface`, `import_surface_buffer()` caches the cursor sprite without mapping the roleless surface as a top-level window or stealing keyboard/pointer focus, and `pointer_set_cursor()` enforces `WL_POINTER_ERROR_ROLE` on `xdg_surface`s and restores focus if a legacy non-XDG surface was mapped before becoming a cursor.
- **Usage:** once `/bin/compositor` is running, launch `havoc /bin/sh` (or `havoc` with default `/bin/sh`) to open an interactive BrisaOS shell inside a Wayland window over `/dev/pts/*`.

---

## Init Service & Virtual Terminal Switching (8.12)

When graphics hardware is present, `init` automatically boots into the compositor instead of leaving `tty1` on a text shell ([`docs/07-init-services.md`](07-init-services.md#multiple-consoles-and-graphical-session)):

- **Boot detection (`init/init.c`):** `detect_graphics_available()` checks that `/proc/cmdline` does not contain `nogfx`, `/dev/dri/card0` exists as a character device, `/dev/tty1` is read/write accessible, and `/bin/compositor` is executable. When true, `init` exports `WAYLAND_DISPLAY=wayland-0` alongside `XDG_RUNTIME_DIR=/run/user/0`, skips [`etc/services.d/tty1.conf`](../etc/services.d/tty1.conf) (`condition=text`), and supervises [`etc/services.d/compositor.conf`](../etc/services.d/compositor.conf) (`condition=graphics`, `exec=/bin/compositor -R`, `tty=/dev/tty1`, `after=devd keymap`, `restart=always`).
- **Text console fallback & concurrent VTs:** passing `nogfx` on the kernel command line or booting without `/dev/dri/card0` runs `/bin/sh` on `tty1` instead. In all boot modes, `tty2.conf` (`/dev/tty2`), `tty3.conf` (`/dev/tty3`), and `ttyS0.conf` (`/dev/ttyS0`) remain live `/bin/sh` sessions.
- **VT session management (`src/compositor/vt.{hpp,cpp}`):** `comp::VtSession` attaches to `STDIN_FILENO` when it is a Linux virtual terminal (`/dev/tty1..tty63`), saves original keyboard/graphics modes, sets `KDSKBMODE(K_OFF)` and `KDSETMODE(KD_GRAPHICS)`, and registers `VT_PROCESS` with `relsig=SIGUSR1` and `acqsig=SIGUSR2`. On cleanup or `vt_restore_terminal()`, it restores `VT_AUTO`, `K_UNICODE`, and `KD_TEXT`.
- **Live VT switching (`Ctrl+Alt+F1..F6`):**
  1. `vt_target_for_shortcut()` intercepts `Ctrl+Alt+F1..F6` in `Compositor::feed_input_event()` and calls `VtSession::switch_to()` (`VT_ACTIVATE`).
  2. When the kernel sends `SIGUSR1`, `Compositor::suspend_session()` closes `evdev` inputs (`gfx_input_close()`), detaches DRM event sources, restores/suspends secondary and primary CRTCs (`drm_suspend_crtc()`), drops DRM master (`drm_drop_master()`), and acknowledges release via `VT_RELDISP(1)` so `fbcon` and text consoles (`tty2`/`tty3`) take over the display and keyboard cleanly.
  3. Switching back (`Alt+F1` / `Ctrl+Alt+F1`) triggers `SIGUSR2`: `VtSession::ack_acquire()` sends `VT_RELDISP(VT_ACKACQ)` and re-asserts `K_OFF` + `KD_GRAPHICS`, then `Compositor::resume_session()` re-acquires DRM master (`drm_set_master()`), restores CRTCs (`drm_resume_crtc()`), reopens `evdev` devices (`gfx_input_reopen()`), re-syncs cursors, and repaints all mapped client windows.

### CLI (`/bin/compositor`)

```bash
compositor [-d /dev/dri/card0] [-m WxH[@HZ]] [-o [NAME:]WxH[@HZ][+X+Y]] [-S [NAME:]SCALE] [-B auto|gpu|sw] [-P auto|sw|hw] [-k KEYMAP] [-r RATE,DELAY] [-s SOCKET] [-t SECONDS] [-R] [-v]
```

- `-d DEV`: DRM device path (default `/dev/dri/card0`).
- `-m WxH[@HZ]`: override primary output's native/preferred resolution and refresh rate.
- `-o [NAME:]WxH[@HZ][+X+Y]`: configure mode, refresh rate, and/or global position for a specific connector (repeatable across monitors, e.g. `-o Virtual-1:1280x720@60+0+0 -o Virtual-2:1920x1080@75+1280+0`).
- `-S [NAME:]SCALE`: configure per-monitor HiDPI scale factor (`1`/`100%`, `1.25`/`125%`, `1.5`/`150%`, `2`/`200%`, repeatable across monitors).
- `-B BACKEND`: composition backend (`auto` default, `gpu` for Mesa GBM/GLES2, or `sw` for `gfx::Canvas`).
- `-P auto|sw|hw`: cursor presentation mode (`auto` prefers the DRM hardware cursor plane with software fallback).
- `-k KEYMAP`: keymap name or path (default `/etc/keymap`).
- `-r RATE,DELAY`: key repeat rate in keys/s (0 disables) and initial delay in ms (default `25,400`).
- `-s SOCKET`: Wayland Unix socket name under `$XDG_RUNTIME_DIR` (default `wayland-0`).
- `-t SECONDS`: exit cleanly after `SECONDS` (`0` runs until `SIGINT`, `SIGTERM`, or `Ctrl+Alt+Backspace`).
- `-R`: run under the crash-restart keeper (see [Crash Safety](#crash-safety-810)); the socket name is fixed (`-s SOCKET` or `wayland-0`).
- `-v`: log client connect/disconnect events, SHM commits, and completed vblank-synced frames.

---

## Testing

- **Host DRM unit tests (`tests/test_gfx.c`, `make unit-test`):** covers `drm_swapchain_flip_async()` and `drm_swapchain_handle_flip_event()` over a pipe with synthetic `DRM_EVENT_FLIP_COMPLETE` records.
- **Host compositor unit tests (`tests/test_compositor.cpp`, `make unit-test`):** exercises `comp::Region` algebra, `generate_xkb_keymap()` / `create_xkb_keymap_fd()` (including parsing and translating `us`, `es`, and `latam` keymaps through upstream `libxkbcommon`), `parse_output_mode_spec()`, `parse_scale_120()`, `ssd_hit_test()` geometry, `vt_target_for_shortcut()` / `VtSession` / `suspend_session()` / `resume_session()`, and `comp::Compositor` with `comp::HeadlessOutput` and forked real `libwayland-client` processes (plus the unmodified third-party `/bin/havoc` binary at 150% HiDPI scale, verifying SSD negotiation, rendered terminal pixels, `BUG-009` cursor focus preservation, typed shell commands over `wl_keyboard` + `libxkbcommon` + PTY, and clean `Alt+F4` close) over a temporary `$XDG_RUNTIME_DIR` Unix socket: socket creation/unlinking, `wl_compositor`/`wl_output`/`wl_shm`/`wl_seat`/`xdg_wm_base`/`zxdg_decoration_manager_v1`/`zxdg_output_manager_v1`/`wp_viewporter`/`wp_fractional_scale_manager_v1` binding, double-buffered SHM surfaces, alpha blending, partial damage tracking, opaque occlusion culling, z-order stacking, clipped software cursor, idle quiescence, pointer/keyboard routing, click-to-focus, implicit drag grabs, `wl_pointer.set_cursor`, XKB keymaps/modifiers/key repeat, `xdg_toplevel` SSD default vs CSD opt-in, interactive SSD titlebar move, bottom-right & anchored-left edge resize, maximize/unmaximize, minimize/restore, `Alt+Tab`, `Alt+Left` CSD drag, `Alt+F4`, SSD close button hover & click, multi-monitor arrangement (`640x480@60` + `800x600@144`), L-shaped pointer union clamping, cross-monitor spanning window rendering, `wl_surface.enter`/`leave`, per-monitor maximize & targeted fullscreen, live vertical rearrangement, per-monitor mode resize, dynamic output removal recovery, simultaneous 4-monitor HiDPI scaling (`100%`, `125%`, `150%`, `200%`), `wp_fractional_scale_v1.preferred_scale` transitions across monitors, 1:1 native fractional-scale rendering via `wp_viewport`, `wl_surface.set_buffer_scale(2)`, HiDPI SSD titlebars & borders, logical-space maximize on 200% output, runtime `set_output_scale()`, `solve_popup_geometry()` (anchor/gravity, flip/slide/resize precedence, multi-monitor work area), ungrabbed tooltips preserving parent keyboard focus, `xdg_popup.reposition`, parent-move tracking, grabbed menus and nested submenus with LIFO `Escape` and outside-click dismissal, protocol error rejection, `SIGBUS` resilience, `Ctrl+Alt+Backspace`, client crash resilience (clients `SIGKILL`ed while holding a popup grab, a cursor surface, a pending frame callback, keyboard focus with a repeating key, or an SSD titlebar move grab; a `SIGSTOP`ped client flooded with ~1 MiB of pointer events without stalling the compositor; raw sockets sending garbage or truncated messages), `zwp_linux_dmabuf_v1` buffer import and `wl_buffer.release` ordering, mock-dispatched `comp::GlRenderer` draw/damage/cleanup calls, Mesa `dlopen()` fallback when libraries are missing, and the `run_respawning()` keeper (lock refusal of a second keeper, restart after an instance `SIGSEGV` while a client connecting during the restart is served, clean `SIGTERM` shutdown with socket and lock removal, and giving up after 5 quick crashes with backoff).
- **GPU composition & fallback QEMU test (`scripts/test-compositor-gpu.sh`, `make test`):** boots plain `virtio-gpu` (`-display none -vga virtio`) to confirm `/lib/ld-musl-x86_64.so.1` + Mesa `.so` installation, clean failure of `-B gpu`, `-B auto` fallback to `backend=sw`, and software capture of a multi-client SSD + popup + alpha scene; when a host DRM render node (`egl-headless`) or X11 display (`sdl,gl=on`) is available, boots `virtio-gpu-gl` (`-vga none -device virtio-gpu-gl-pci`), verifies `-B sw` override and `backend=gpu(virgl`, and compares the GPU screenshot against the software screenshot with `scripts/screenshot-compare.py`.
- **Headless QEMU compositor test (`scripts/test-compositor.sh`, `make test`):** boots QEMU with `-display none -vga virtio` (`nogfx` on kernel cmdline so the test launches the compositor explicitly) and an initramfs overlay containing [`tests/test_wl_client.c`](../tests/test_wl_client.c); verifies `$XDG_RUNTIME_DIR=/run/user/0`, runs `/bin/compositor -m 800x600 -P sw -v -t 0`, connects real static `libwayland-client` processes using `wl_shm`, `wl_seat`, `xdg-shell`, `xdg-decoration`, `xdg-output`, `viewporter`, and `fractional-scale-v1`, verifies `zxdg_output_v1` logical geometry, `seat0`/XKB keymap/`repeat_info(25, 400)`, concurrent SHM surfaces & alpha blending, incremental partial damage (`dmg < 10000 px`), ~0% idle CPU usage and zero idle flips over 2 seconds, real PS/2 pointer enter/click-to-focus/keyboard routing between two clients, an `xdg_toplevel` SSD window with rendered Inter title text, active border, stacked `xdg_popup`, and working SSD close button (cleaning up both toplevel and popup) via QEMU `screendump` and PS/2 mouse, clean `SIGTERM` shutdown and socket unlinking, HiDPI 150% mode (`-m 1280x800 -S 150%` → `xdg_out=853x533+0+0`, `scale=2`, `pref_scale=180`), `-o Virtual-1:800x600+0+0` output spec flag, `-P auto` hardware cursor activation on `virtio-gpu`, and `compositor -R` crash restart (`kill -SEGV` of the instance under a mapped `xdg_toplevel` + popup client: the keeper restarts it, the old client reports the lost connection, a new client and the shell keep working, and `kill` of the keeper removes the socket).
- **Headless QEMU third-party client test (`scripts/test-thirdparty.sh`, `make test`):** boots BrisaOS with `virtio-gpu`, launches unmodified `/bin/havoc /bin/sh` against `/bin/compositor` at both `100%` (`800x600`) and `150%` HiDPI (`1280x800`), verifies SSD titlebar + accent border + terminal prompt rendering via QEMU `screendump`, injects real PS/2 keyboard input (including Shift modifiers) through `evdev` → `compositor` → `wl_keyboard`/XKB → `havoc`/`libxkbcommon` → PTY → `/bin/sh` (`TERM=xterm-256color`), and confirms clean `Alt+F4` (`xdg_toplevel.close`) teardown.
- **Headless QEMU compositor-service & VT switch test (`scripts/test-compositor-service.sh`, `make test`):** boots QEMU with `virtio-gpu` without `nogfx`, verifying that `init` skips `tty1` and supervises `/bin/compositor -R` on `/dev/tty1`, exports `WAYLAND_DISPLAY=wayland-0`, connects a Wayland client automatically, keeps `tty2`/`tty3` active, switches cleanly to `tty2` via `Ctrl+Alt+F2` (dropping DRM master and revealing `fbcon` for shell commands), and switches back to `tty1` via `Alt+F1` (re-acquiring DRM master and repainting the surviving client).
- **Boot & environment tests (`scripts/boot-test.sh`, `scripts/test-env.sh`):** verify `XDG_RUNTIME_DIR=/run/user/0` (`0700`), `/bin/compositor`, and `/bin/havoc -v`.

---

## Runtime Control Socket & Keymap Reload (`compositor-ctl.sock`, ADR 0020)

Per [ADR 0020](decisions/0020-settings-live-sync.md), `comp::Compositor` binds `$XDG_RUNTIME_DIR/compositor-ctl.sock` (`chmod 0600`) inside its `wl_event_loop` (~0% idle CPU) to apply live runtime configuration changes without restarting active client sessions:

- `SET_OUTPUT_SCALE <id|name|0> <pct>`: converts percentage (`100..400`) to `scale_120` and calls `set_output_scale()`.
- `SET_OUTPUT_POS <id|name|0> <x> <y>`: calls `set_output_position()`.
- `SET_KEYMAP <name|path>`: invokes `Compositor::set_keymap()`, reloads `gfx_keymap`, and broadcasts updated `wl_keyboard.keymap` memfds to bound keyboard resources.
- `SET_REPEAT <rate> <delay>`: invokes `set_key_repeat()` and sends updated `wl_keyboard.repeat_info`.
- `GET_STATE`: reports active keymap name, repeat rate/delay, and output count.

Covered in `tests/test_compositor.cpp` (`test_compositor_ctl_socket`) and QEMU (`scripts/test-settings.sh`).
