# Graphics Foundation

This document covers WinLinux's direct kernel graphics stack (roadmap Phase 7, milestone `v0.8`): talking directly to Linux DRM/KMS and `evdev` without X11 or external display servers, rendering 2D primitives, shaped UTF-8 text, and raster/vector images in C++, managing software and hardware cursors, and verifying visual output via headless QEMU screenshot tests.

---

## Overview

| Component | Installed as / Output | Source | Purpose |
| :--- | :--- | :--- | :--- |
| DRM/KMS backend | linked into `drmtest`, `gfxdemo` | [`src/gfx/drm.h`](../src/gfx/drm.h), [`drm.c`](../src/gfx/drm.c) | Connector/CRTC/mode discovery, dumb buffers, vblank page flips, hotplug resize, HW cursor plane |
| 2D canvas | linked into `gfxdemo` | [`src/gfx/canvas.hpp`](../src/gfx/canvas.hpp), [`canvas.cpp`](../src/gfx/canvas.cpp) | `ARGB8888`/`XRGB8888` Porter-Duff alpha blending, clipping, rects, rounded rects, lines |
| Text & fonts | linked into `gfxdemo`; `/usr/share/fonts/*` | [`src/gfx/text.hpp`](../src/gfx/text.hpp), [`text.cpp`](../src/gfx/text.cpp) | UTF-8 decoding, HarfBuzz shaping (`GPOS` kerning), FreeType antialiasing, glyph cache, wrapping |
| Image loader | unit-tested (`test_image`) | [`src/gfx/image.hpp`](../src/gfx/image.hpp), [`image.cpp`](../src/gfx/image.cpp) | PNG, JPEG, and SVG decoding into `ARGB8888` plus alpha/bilinear scaled blitting |
| Evdev input & keymaps | linked into `inputtest`, `gfxdemo` | [`src/gfx/input.h`](../src/gfx/input.h), [`input.c`](../src/gfx/input.c), [`keymap.h`](../src/gfx/keymap.h), [`keymap.c`](../src/gfx/keymap.c) | Non-blocking `/dev/input/event*` polling, hotplug, touchpad/tablet/mouse normalization, `.map` + dead keys |
| Mouse cursor | linked into `gfxdemo` | [`src/gfx/cursor.hpp`](../src/gfx/cursor.hpp), [`cursor.cpp`](../src/gfx/cursor.cpp) | Procedural `Arrow`/`IBeam`/`Crosshair` sprites with HW cursor plane and SW fallback |
| DRM/KMS CLI test | `/bin/drmtest` | [`src/gfx/drmtest.c`](../src/gfx/drmtest.c) | Mode listing, solid fills, tear-test flips, live resolution switching, cursor plane tests |
| Input CLI test | `/bin/inputtest` | [`src/gfx/inputtest.c`](../src/gfx/inputtest.c) | Prints normalized keyboard and pointer events from active `evdev` devices |
| Interactive demo | `/bin/gfxdemo` | [`src/gfx/gfxdemo.cpp`](../src/gfx/gfxdemo.cpp), [`demo_scene.hpp`](../src/gfx/demo_scene.hpp), [`demo_scene.cpp`](../src/gfx/demo_scene.cpp) | Vblank-synced window card following the mouse with live font, cursor, and click feedback |
| Screenshot harness | CI / `make screenshot-test` | [`scripts/screenshot-compare.py`](../scripts/screenshot-compare.py), [`screenshot-harness.sh`](../scripts/screenshot-harness.sh) | Captures headless QEMU `screendump`s and compares them against PNG references in [`tests/screenshots/`](../tests/screenshots/) |

---

## DRM/KMS Layer (`src/gfx/drm.c`)

WinLinux talks directly to `/dev/dri/card0` through the kernel's DRM UAPI headers (`<drm/drm.h>`, `<drm/drm_mode.h>`, symlinked into `build/uapi/drm/` by [`scripts/uapi-headers.sh`](../scripts/uapi-headers.sh)) rather than pulling in `libdrm`. The kernel configuration already enables `CONFIG_DRM`, `CONFIG_DRM_KMS_HELPER`, `CONFIG_DRM_VIRTIO_GPU`, `CONFIG_DRM_VIRTIO_GPU_KMS`, and `CONFIG_DRM_BOCHS`, and [`etc/devd.rules`](../etc/devd.rules) sets `0660` permissions on `/dev/dri/*`.

### Single-Buffer Modeset (7.1)

[`src/gfx/drm.h`](../src/gfx/drm.h) and [`src/gfx/drm.c`](../src/gfx/drm.c) implement the KMS setup path:

1. **Open and capability check (`drm_open`):** opens `/dev/dri/card0`, verifies `DRM_CAP_DUMB_BUFFER`, queries `DRM_IOCTL_MODE_GETRESOURCES`, and probes connectors via `DRM_IOCTL_MODE_GETCONNECTOR` to pick the first connected output with modes.
2. **Mode and CRTC selection:** selects the `DRM_MODE_TYPE_PREFERRED` mode (falling back to the largest resolution) and binds to the connector's active encoder/CRTC or the first compatible CRTC from `possible_crtcs`. Saves the current CRTC state with `DRM_IOCTL_MODE_GETCRTC`.
3. **Dumb buffer allocation (`drm_fb_create`):** calls `DRM_IOCTL_MODE_CREATE_DUMB` (32 bpp), registers it as an `XRGB8888` framebuffer (`depth=24, bpp=32`) via `DRM_IOCTL_MODE_ADDFB`, and maps it into user space via `DRM_IOCTL_MODE_MAP_DUMB` + `mmap()`.
4. **Scanout and cleanup (`drm_set_crtc`, `drm_restore_crtc`, `drm_fb_destroy`, `drm_close`):** draws into the mapped buffer respecting `pitch`, scans it out with `DRM_IOCTL_MODE_SETCRTC`, and restores the previous CRTC before destroying the framebuffer on exit.

### Double Buffering and Vblank-Synced Page Flips (7.2)

`struct drm_swapchain` in [`src/gfx/drm.h`](../src/gfx/drm.h) / [`src/gfx/drm.c`](../src/gfx/drm.c) eliminates tearing by alternating two full-screen dumb buffers:

1. **Initialization (`drm_swapchain_init`):** allocates `bufs[0]` and `bufs[1]` at the active mode's dimensions, clears both, and sets the CRTC to `bufs[0]` (`front = 0`).
2. **Off-screen rendering (`drm_swapchain_back`):** returns `&bufs[front ^ 1]` so all pixel writes happen off-screen while the display scans out the front buffer.
3. **Vblank-synced presentation (`drm_swapchain_flip`):** submits `DRM_IOCTL_MODE_PAGE_FLIP` with `DRM_MODE_PAGE_FLIP_EVENT` and a monotonically increasing `user_data` cookie, then uses `poll()` + `read()` on the DRM file descriptor until `drm_parse_flip_events()` matches the corresponding `DRM_EVENT_FLIP_COMPLETE` event. Only after vblank completion does `front` swap.

### Mode Handling and Resolution Changes (7.3)

`struct drm_device` retains the connector's complete mode table (`modes`, `mode_count`, `preferred_mode_idx`) and physical dimensions (`mm_width`, `mm_height`):

- **Native resolution selection (`drm_select_preferred_mode`):** prefers modes tagged with `DRM_MODE_TYPE_PREFERRED`, falling back to the highest pixel area and refresh rate (`drm_mode_refresh_hz`, computed from `clock / (htotal * vtotal)` when `vrefresh` is zero).
- **Mode lookup (`drm_parse_mode_spec`, `drm_find_mode`):** parses `WxH` or `WxH@HZ` specs and matches exact refresh rates or picks the preferred/highest refresh rate for a given resolution.
- **Glitch-free resolution changes (`drm_swapchain_resize`):** allocates a new pair of dumb buffers at the target resolution, switches the CRTC atomically with `DRM_IOCTL_MODE_SETCRTC`, and only destroys the old buffers after the new framebuffer is scanning out (preserving the previous mode on failure).
- **Hotplug refresh (`drm_open_hotplug_socket`, `drm_poll_hotplug`, `drm_refresh_modes`):** listens for kernel `NETLINK_KOBJECT_UEVENT` messages carrying `SUBSYSTEM=drm` + `HOTPLUG=1`, force-probes the connector (`count_modes = 0`), and resizes the active swapchain when the preferred mode changes (e.g., on QEMU window resize).

### Test Program (`/bin/drmtest`)

[`src/gfx/drmtest.c`](../src/gfx/drmtest.c) is installed as `/bin/drmtest`:

```bash
drmtest [-d /dev/dri/card0] [-l] [-m WxH[@HZ]] [-r WxH[@HZ]] [-c RRGGBB] [-f FRAMES] [-P sw|hw|auto] [-t SECONDS]
```

- `-l`: prints the connected output (`Virtual-1`, physical size in mm) and every supported mode with `(preferred)` / `(current)` markers.
- `-m WxH[@HZ]`: overrides the default native/preferred resolution with a specific mode.
- `-r WxH[@HZ]`: runs `FRAMES` flips in the starting mode, dynamically resizes the swapchain to `WxH[@HZ]` via `drm_swapchain_resize()`, and performs `FRAMES` more flips at the new resolution.
- `-c RRGGBB`: fills the screen (or tear-test background) with `XRGB8888` color (default `1e64c8`).
- `-f FRAMES`: runs `FRAMES` double-buffered, vblank-synced page flips with a white vertical bar sweeping smoothly left-to-right across the screen (classic tear test).
- `-P sw|hw|auto`: exercises software cursor compositing (`sw`), the DRM hardware cursor plane (`hw`), or automatic hardware-with-software fallback (`auto`) in single-buffer mode.
- `-t SECONDS`: holds the final frame for `SECONDS` (`0` waits until `SIGINT`/`SIGTERM`; defaults to `3` in single-buffer mode and immediate exit after `-f FRAMES`), reacting to DRM hotplug resize events while holding a swapchain, then cleanly restores the text console.

---

## 2D Drawing Library (C++, `src/gfx/canvas.hpp` / `canvas.cpp`) (7.4)

The first C++ component in WinLinux builds with minimal C++17 linked statically against `musl` (`REALGCC=g++ musl-gcc -static -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Wall -Wextra -Werror -O2`), avoiding external C++ runtime dependencies and keeping static binaries in the tens-of-kilobytes range.

`gfx::Canvas` operates directly on caller-owned `ARGB8888`/`XRGB8888` (`uint32_t`) pixel buffers with arbitrary row strides (`stride_bytes`), making it directly usable on DRM dumb buffers as well as off-screen surfaces:

- **Alpha blending (`gfx::blend_argb`):** straight-alpha Porter-Duff `source-over` blending with exact integer rounding (`(x + 128 + ((x + 128) >> 8)) >> 8`) and fast paths for opaque destinations and `a == 0` / `a == 255`.
- **Clipping (`set_clip`, `intersect_clip`, `reset_clip`):** overflow-safe `int64_t` rectangle intersection enforced by every primitive.
- **Rectangles (`fill_rect`, `stroke_rect`):** solid and alpha-blended fills; `stroke_rect` draws four disjoint bands so translucent borders never double-blend at corners.
- **Rounded rectangles (`fill_rounded_rect`, `stroke_rounded_rect`):** analytical rounded-box signed-distance function (SDF) evaluated at pixel centers with 1-pixel smooth anti-aliasing on corners, interior fast paths, and single-pass translucent borders.
- **Lines (`draw_line`, `draw_line_aa`, `draw_line_thick`):** Cohen-Sutherland pre-clipped crisp Bresenham lines, Xiaolin Wu anti-aliased 1-pixel lines, and single-pass anti-aliased thick capsule lines with rounded caps.

---

## Text Rendering (7.6)

Per [ADR 0009](decisions/0009-font-rendering.md), WinLinux uses **FreeType (`2.14.3`)** for antialiased outline rasterization and **HarfBuzz (`15.2.0`)** for OpenType shaping (`GSUB`/`GPOS` kerning, ligatures, and Unicode scripts), both pinned, SHA-256-verified, and compiled statically with `musl-gcc` by [`scripts/build-text-deps.sh`](../scripts/build-text-deps.sh):

- **Trimmed FreeType (`build/freetype/lib/libfreetype.a`):** compiled with only `truetype`, `cff`, `sfnt`, `autofit`, `pshinter`, `psaux`, `psnames`, `smooth`, and variable-font (`ftmm`) support, without `zlib`/`bzip2`/`png`/`brotli`/HarfBuzz integration (avoiding the FreeType↔HarfBuzz circular dependency).
- **HarfBuzz amalgamation (`build/harfbuzz/lib/libharfbuzz.a`):** compiled from `harfbuzz.cc` with `-std=c++17 -fno-exceptions -fno-rtti -DHB_NO_MT -DHB_LEAN` and HarfBuzz's built-in OpenType font functions (`hb-ot`). Measured against a static graphical binary (`test_text` linked with `-Wl,--gc-sections`), `HB_LEAN` saves ~340 KB stripped (~1.3 MiB stripped vs ~1.6 MiB stripped with default HarfBuzz, compared to ~89 KiB for `test_canvas` without text) while keeping identical OpenType `GPOS` kerning and rendering output.
- **Default fonts (`/usr/share/fonts/`):** `Inter-Regular.ttf` (402 KiB), `Inter-SemiBold.ttf` (410 KiB), `CascadiaMono.ttf` (688 KiB), plus `Inter-OFL.txt` and `CascadiaMono-OFL.txt` (~1.5 MiB uncompressed, ~800 KiB compressed in the initramfs).

[`src/gfx/text.hpp`](../src/gfx/text.hpp) and [`src/gfx/text.cpp`](../src/gfx/text.cpp) expose `gfx::Font`, `gfx::TextOptions`, `gfx::TextMetrics`, and `gfx::utf8_decode()`:

- **Memory-backed loading (`load_file`, `load_memory`, `set_pixel_size`):** loads the font once into memory and shares it read-only between `FT_New_Memory_Face` and `hb_blob_create`, synchronizing `FT_Set_Pixel_Sizes` with `hb_font_set_scale` / `hb_font_set_ppem`.
- **UTF-8 & glyph cache:** validates UTF-8 codepoints (replacing malformed sequences with `U+FFFD`), shapes each line with HarfBuzz (`GPOS` kerning on by default, toggleable via `TextOptions::kerning`), rasterizes 8-bit grayscale glyphs via FreeType (`FT_RENDER_MODE_NORMAL`) into a 256-slot cache, and alpha-blends coverage onto `gfx::Canvas` respecting `canvas.clip()`.
- **Line layout (`measure_text`, `draw_text`):** supports explicit `\n`/`\r\n` newlines, word wrapping to `max_width` (with UTF-8 codepoint fallback for oversized words), configurable `line_height`, and `Left`/`Center`/`Right` alignment.

---

## Image Loading (PNG, JPEG, SVG) (7.7)

Per [ADR 0010](decisions/0010-image-libraries.md), WinLinux decodes raster and vector images using pinned, SHA-256-verified pure-C libraries compiled statically with `musl-gcc` by [`scripts/build-image-libs.sh`](../scripts/build-image-libs.sh) into `build/imagelibs/` (zero extra host build tools such as `cmake` or `meson`):

- **PNG (`zlib 1.4` + `libpng 1.6.59`):** handles RGB, RGBA, grayscale, palette + `tRNS`, 16-bit (stripped to 8-bit), and interlaced PNGs with `setjmp` error handling and strict dimension/pixel-count caps (`16384` max side, `64M` max pixels).
- **JPEG (IJG `libjpeg 9f`):** decodes baseline, progressive, RGB, and grayscale JPEGs via `jpeg_mem_src` with a custom `setjmp` error manager so malformed inputs fail cleanly instead of exiting.
- **SVG (`plutovg 1.3.3` + `plutosvg 0.0.8`):** rasterizes SVG icons (paths, rounded shapes, strokes, opacity, linear/radial gradients, transforms, `viewBox`) at intrinsic, aspect-preserving, or explicit target pixel dimensions, un-premultiplying `plutovg`'s premultiplied ARGB32 surface back to straight-alpha `ARGB8888`.
- **Measured footprint:** the full static `test_image` binary (linking `libplutosvg`, `libplutovg`, `libpng`, `libz`, `libjpeg`, and `gfx::Canvas` with `-Wl,--gc-sections`) is ~694 KiB stripped (~755 KiB unstripped).

[`src/gfx/image.hpp`](../src/gfx/image.hpp) and [`src/gfx/image.cpp`](../src/gfx/image.cpp) provide `gfx::Image` (move-only straight-alpha `ARGB8888` pixel buffer), `gfx::detect_image_format()` (magic-byte/XML detection for `load_memory`/`load_file`), `gfx::blit_image()`, and `gfx::blit_image_scaled()` (premultiplied-space bilinear filtering with active clip enforcement).

---

## Evdev Input & Keyboard Layout Mapping (7.8)

Per [ADR 0011](decisions/0011-keyboard-layout-mapping.md), graphical input reads Linux `evdev` directly (`/dev/input/event*`) and reuses WinLinux's `/usr/share/keymaps/*.map` (`us`, `es`, `latam`) and `/etc/keymap`:

- **Keymap engine (`src/gfx/keymap.h` / `keymap.c`):** parses `.map` tables (`plain`, `shift`, `altgr`), tracks physical Left/Right modifier keys (`Shift`, `Ctrl`, `Alt`, `AltGr`, `Super`) plus `CapsLock`/`NumLock` toggles, applies Caps Lock to Latin letters including `ñ`/`Ñ` and `ç`/`Ç`, suppresses text emission during `Ctrl`/`Alt`/`Super` shortcuts, and composes dead keys (`dead_acute`, `dead_grave`, `dead_circumflex`, `dead_tilde`, `dead_diaeresis`, `dead_cedilla` -> e.g. `é`, `ü`, `à`, `ô`, `ñ`, `ç`) into UTF-8.
- **Evdev manager (`src/gfx/input.h` / `input.c`):** classifies devices with `input_classify()` ([`src/utils/input_class.h`](../src/utils/input_class.h)), opens keyboards, mice, touchpads, and touchscreens non-blocking, listens for kernel `NETLINK_KOBJECT_UEVENT` (`SUBSYSTEM=input`) hotplug add/remove events, and normalizes `struct input_event` streams across `SYN_REPORT` into `struct gfx_input_event`:
  - `GFX_INPUT_KEY`: keycode, press/release/repeat, modifiers, Unicode codepoint, and UTF-8 text.
  - `GFX_INPUT_POINTER_MOTION`: coalesced relative mouse deltas (`REL_X`/`REL_Y`) and touchpad single-finger relative deltas (`ABS_X`/`ABS_Y` or `ABS_MT_POSITION_*` while `BTN_TOUCH` is held, without jumps across finger lifts).
  - `GFX_INPUT_POINTER_ABS`: absolute pointers (`usb-tablet`, touchscreen) normalized to `[0..65535]` and scaled to the active screen resolution.
  - `GFX_INPUT_POINTER_BUTTON` / `GFX_INPUT_POINTER_SCROLL`: mouse buttons (`BTN_LEFT`..`BTN_EXTRA`) and vertical/horizontal wheel ticks.
- **Test utility (`/bin/inputtest`, [`src/gfx/inputtest.c`](../src/gfx/inputtest.c)):** opens active evdev devices with `-k KEYMAP`, `-n MAX_EVENTS`, and `-t TIMEOUT_MS`, printing every normalized keyboard and pointer event.

---

## Mouse Cursor (Software & Hardware Plane) (7.9)

WinLinux supports both a composited **software mouse cursor** and a zero-redraw **DRM hardware cursor plane**, with automatic fallback when a driver does not expose a cursor plane:

- **DRM hardware cursor plane (`src/gfx/drm.h` / `drm.c`):**
  - `drm_cursor_init()` queries `DRM_CAP_CURSOR_WIDTH` / `DRM_CAP_CURSOR_HEIGHT` (defaulting to `64×64`) and allocates a 32-bpp dumb buffer mapped into user space.
  - `drm_argb_premultiply()` and `drm_cursor_blit_argb()` convert straight-alpha `ARGB8888` sprites into the premultiplied `ARGB8888` pixel format required by Linux KMS cursor planes.
  - `drm_cursor_set_image()`, `drm_cursor_move()`, `drm_cursor_hide()`, and `drm_cursor_destroy()` program the CRTC cursor plane via `DRM_IOCTL_MODE_CURSOR2` (passing `hot_x`/`hot_y` for hypervisors such as `virtio-gpu`), falling back to `DRM_IOCTL_MODE_CURSOR` when `CURSOR2` is unsupported.
- **C++ cursor manager (`src/gfx/cursor.hpp` / `cursor.cpp`):**
  - `gfx::make_cursor_sprite()` procedurally generates anti-aliased `ARGB8888` cursor shapes (`Arrow` — a 24×24 Windows 11-inspired white pointer with crisp dark border and soft drop shadow — plus `IBeam` and `Crosshair`).
  - `gfx::Cursor` tracks screen bounds, clamping (`move_to`, `move_by`), visibility, and presentation mode (`CursorMode::Auto`, `Software`, `Hardware`). In `Auto` mode, `attach_drm()` activates the DRM hardware cursor plane when available and falls back seamlessly to software rendering on `gfx::Canvas` (`draw_software()` becomes a no-op while hardware scanout is active).
- **`drmtest -P sw|hw|auto`:** exercises software cursor rendering, DRM hardware cursor plane upload/move/hide, and automatic fallback directly on `/dev/dri/card0`.

---

## GPU Acceleration Strategy (7.10)

Per [ADR 0012](decisions/0012-gpu-acceleration.md), Phase 7 stays **software-only** (`gfx::Canvas` + DRM dumb buffers + DRM hardware cursor plane) so all binaries remain statically linked against `musl`, no extra host build tools (`meson`/`ninja`/LLVM) are required yet, and headless QEMU `screendump` tests remain deterministic on GPU-free CI runners.

GPU-accelerated composition (**Mesa EGL + OpenGL ES 2/3 on GBM** with gallium drivers `virgl`, `iris`, and `radeonsi`) is scheduled as task 8.14 in Phase 8 behind the compositor's output/present/damage interface, keeping `gfx::Canvas` as the universal fallback when no GPU driver is available.

---

## Interactive Graphics Demo (`/bin/gfxdemo`) (7.11)

[`src/gfx/demo_scene.hpp`](../src/gfx/demo_scene.hpp), [`src/gfx/demo_scene.cpp`](../src/gfx/demo_scene.cpp), and [`src/gfx/gfxdemo.cpp`](../src/gfx/gfxdemo.cpp) combine the entire Phase 7 graphics stack into an interactive program installed as `/bin/gfxdemo`:

```bash
gfxdemo [-d /dev/dri/card0] [-m WxH[@HZ]] [-P auto|sw|hw] [-k KEYMAP] [-x X] [-y Y] [-t SECONDS] [-v]
```

- **Scene layout (`demo_window_rect`, `demo_render_frame`):** draws a dark Fluent-inspired desktop backdrop, a bottom status bar (`WxH @ Hz`, cursor mode), and a rounded window card with soft drop shadow, titlebar (`Inter-SemiBold`), caption glyphs, wrapped description (`Inter-Regular`), and a live monospace coordinate panel (`CascadiaMono`). The window centers its titlebar under the mouse pointer and clamps cleanly within screen margins and above the status bar; holding the left mouse button highlights the window border in Fluent accent blue (`#4cc2ff`).
- **Vblank-synced event loop:** opens `/dev/dri/card0` with a double-buffered `drm_swapchain`, initializes `gfx::Cursor` (preferring the DRM hardware cursor plane in `auto` mode, or drawing in software with `-P sw`), reads keyboard/pointer events via `gfx_input`, and reacts to DRM hotplug resizes. Incoming pointer events coalesce per vblank so the window follows the mouse smoothly at the display's refresh rate without tearing, while staying idle in `poll()` when no input arrives. Pressing `Esc`, `Q`, or `Ctrl+C` (or reaching `-t SECONDS`) restores the text console cleanly.
- **Deterministic test mode (`-v`):** logs each completed vblank-synced frame (`[FRAME] flips=N pos=X,Y win=WX,WY btn=B`) so headless QEMU tests can synchronize `screendump` captures without timing races.

---

## Screenshot-Based Test Harness (7.12)

To catch visual regressions in CI without requiring a display or third-party image libraries, WinLinux ships a reusable headless QEMU screenshot harness:

- **Image comparator ([`scripts/screenshot-compare.py`](../scripts/screenshot-compare.py)):** pure Python 3 standard-library tool that decodes QEMU binary `P6` PPM screendumps, ASCII `P3` PPMs, and 8-bit RGB/RGBA PNGs (all 5 scanline filters), writes compact lossless PNGs via `zlib`, and compares actual frames against reference PNGs with configurable `--channel-tol` (per-channel RGB delta, default `2`) and `--max-diff-pct` (percentage of pixels allowed to exceed `--channel-tol`, default `0.1%`). On mismatch it prints the first differing pixel and bounding box and writes both `<name>.actual.png` and a highlighted `<name>.diff.png` into `build/screenshots/`.
- **Reusable QEMU harness ([`scripts/screenshot-harness.sh`](../scripts/screenshot-harness.sh)):** bash helper library (`ss_init`, `ss_vm_start`, `ss_send`, `ss_wait_for`, `ss_mon`, `ss_capture_and_compare`, `ss_vm_poweroff`, `ss_finish`) that boots QEMU once with `-display none -vga virtio`, captures `screendump`s, runs comparisons, and supports `UPDATE_SCREENSHOT_REFS=1` (`make update-screenshots`) to record or refresh reference PNGs under [`tests/screenshots/`](../tests/screenshots/).
- **Regression suite ([`scripts/test-screenshots.sh`](../scripts/test-screenshots.sh)):** invoked by `make screenshot-test` and `make test`; compares `drm_solid_800x600`, `gfxdemo_initial`, and `gfxdemo_moved_clicked` against their committed reference PNGs. GitHub Actions CI ([`.github/workflows/ci.yml`](../.github/workflows/ci.yml)) uploads `build/test-screenshots.log` and any failing `build/screenshots/*.png` diffs as workflow artifacts.

---

## Testing

- **Host DRM unit tests (`make unit-test`):** [`tests/test_gfx.c`](../tests/test_gfx.c) verifies hex color parsing, connector type naming, refresh rate calculation, `WxH[@HZ]` parsing, preferred/matching mode selection, CRTC bitmask matching, stride-aware framebuffer fills and clipped rectangles, swapchain front/back alternation, `DRM_EVENT_FLIP_COMPLETE` stream parsing, DRM hotplug uevent detection, and premultiplied `ARGB8888` cursor blitting.
- **Host 2D canvas reference tests (`make unit-test`):** [`tests/test_canvas.cpp`](../tests/test_canvas.cpp) verifies analytical invariants (Porter-Duff values, stride padding preservation, 4-way rounded-corner symmetry, non-overlapping translucent strokes, strict clip boundaries, extreme line coordinates) and compares four 64×64 rendered scenes pixel-for-pixel against plain-text PPM (`P3`) reference images under [`tests/ref/`](../tests/ref/) (`rect_blend.ppm`, `rounded_rect.ppm`, `lines.ppm`, `clipping.ppm`).
- **Host text rendering tests (`make unit-test`):** [`tests/test_text.cpp`](../tests/test_text.cpp) verifies UTF-8 decoding edge cases, loading of Inter Regular/SemiBold and Cascadia Mono, monospace uniformity, smooth 8-bit antialiasing, real OpenType `GPOS` kerning (`AV`, `To`), explicit newlines, word wrapping, left/center/right alignment, clip enforcement, and pixel-for-pixel comparison against [`tests/ref/text_layout.ppm`](../tests/ref/text_layout.ppm).
- **Host image loading tests (`make unit-test`):** [`tests/test_image.cpp`](../tests/test_image.cpp) verifies PNG (interlaced RGBA, palette+`tRNS`, grayscale file), JPEG (baseline RGB, progressive grayscale), SVG (intrinsic size, scaled, aspect-preserving), corrupt/truncated input rejection, alpha blitting, bilinear scaling, clipping, and pixel-for-pixel comparison against [`tests/ref/image_blit.ppm`](../tests/ref/image_blit.ppm).
- **Host cursor unit tests (`make unit-test`):** [`tests/test_cursor.cpp`](../tests/test_cursor.cpp) verifies procedural `Arrow`/`IBeam`/`Crosshair` cursor sprites, bounds clamping, visibility toggling, automatic software fallback when no hardware plane is attached, edge clipping, and pixel-for-pixel comparison against [`tests/ref/cursor_sw.ppm`](../tests/ref/cursor_sw.ppm).
- **Host demo scene unit tests (`make unit-test`):** [`tests/test_gfxdemo.cpp`](../tests/test_gfxdemo.cpp) verifies `demo_window_rect()` tracking and clamping, deterministic rendering, title text ink, software cursor compositing, mouse-moved redraws, and left-click accent border highlighting.
- **Host screenshot harness unit tests (`make unit-test`):** [`tests/test_screenshot_harness.py`](../tests/test_screenshot_harness.py) tests `P6`/`P3`/PNG (RGB/RGBA, filters 0–4) decoding, lossless PNG encoding, `--update`, exact and tolerant comparison thresholds, dimension mismatch handling, diff PNG generation, and stale artifact cleanup.
- **Host evdev input tests (`make unit-test`):** [`tests/test_gfx_input.c`](../tests/test_gfx_input.c) loads `us`, `es`, and `latam` keymaps, tests Shift/CapsLock/AltGr/Ctrl and dead-key composition (`ñ`, `Ñ`, `€`, `é`, `ü`, `@`), and feeds synthetic `struct input_event` streams for relative mice, wheel scroll, absolute tablets, and touchpads.
- **Headless QEMU evdev input test ([`scripts/test-gfx-input.sh`](../scripts/test-gfx-input.sh)):** boots QEMU, runs `inputtest -k es`, injects real keyboard (`ñ`, `é`, `€`) and PS/2 mouse motion + left button events via the QEMU monitor, and verifies every decoded event end-to-end.
- **Headless QEMU DRM test ([`scripts/test-drm.sh`](../scripts/test-drm.sh)):** boots QEMU with `-display none -vga virtio`, checks `/dev/dri/card0` and `/usr/share/fonts`, tests single-buffer solid fill (`#1188ee`), double-buffered vblank-synced page flips (`drmtest -f 8 -c 224488 -t 0`), mode listing (`drmtest -l`), unsupported mode rejection (`drmtest -m 9999x9999`), explicit mode selection (`800x600`), live resolution switching (`1280x800` → `1024x768`), software cursor rendering (`drmtest -P sw`), and DRM hardware cursor plane activation/movement (`drmtest -P hw` / `-P auto`), verifying dimensions and pixels via QEMU `screendump` at each step.
- **Headless QEMU graphics demo test ([`scripts/test-gfxdemo.sh`](../scripts/test-gfxdemo.sh)):** boots QEMU with `-display none -vga virtio`, launches `gfxdemo -m 800x600 -P sw -x 400 -y 300 -v -t 0`, captures a `screendump` of the initial frame, injects PS/2 mouse motion (`mouse_move 110 -70`) and left click (`mouse_button 1`), captures a second `screendump` after the vblank flip, verifies the window, text, accent border, and cursor moved cleanly, exits via `sendkey esc`, and confirms `-P auto` activates the hardware cursor plane.
- **Headless QEMU screenshot suite ([`scripts/test-screenshots.sh`](../scripts/test-screenshots.sh)):** boots QEMU once with `-display none -vga virtio` and verifies full-frame `screendump` captures (`drm_solid_800x600`, `gfxdemo_initial`, `gfxdemo_moved_clicked`) against committed lossless PNG references under [`tests/screenshots/`](../tests/screenshots/) using configurable channel and pixel-ratio tolerances.

---

## Known Limitations and Future Work

- **Software rendering only:** Phase 7 renders all frames on the CPU into DRM dumb buffers (aside from the hardware cursor plane); GPU composition via Mesa EGL/GLES2 on GBM arrives in Phase 8 (`8.14`) per [ADR 0012](decisions/0012-gpu-acceleration.md).
- **Single display output:** `drm_open()` selects the first connected connector; multi-monitor arrangement and per-display HiDPI scale factors are deferred to Phase 8 (`8.7`–`8.8`).
- **Fixed font paths:** `gfx::Font` loads `/usr/share/fonts/` paths directly without `fontconfig`; script-fallback fonts (e.g. Noto) and `fontconfig` integration will be evaluated when third-party Wayland clients arrive.
- **Console keymap reuse:** `src/gfx/keymap.c` reads `/usr/share/keymaps/*.map` (`us`, `es`, `latam`); adopting `libxkbcommon` is deferred to Phase 8 if Wayland `wl_keyboard.keymap` support is chosen (`8.1`).
- **Image decoders not yet in initramfs binaries:** `build/imagelibs/` (`libpng`, `libjpeg`, `plutosvg`, `plutovg`, `zlib`) is compiled and verified in `make check` and `make unit-test` (`test_image`), ready to be linked into the compositor, desktop shell wallpaper/icons, and Image Viewer in Phases 8–11.
