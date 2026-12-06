# 0017: UI toolkit for native apps and the desktop

- **Status:** Accepted
- **Date:** 2026-12-06
- **Roadmap task:** 9.1

## Context

Phase 9 builds the one C++ toolkit that the desktop shell (Phase 10) and every native app (Phase 11) use. It needs an event loop and Wayland client connection (9.2), layout (9.3), about 16 widgets (9.4), text editing (9.5), a Windows 11-inspired theme engine with light/dark modes and an accent color (9.6), animations (9.7), accessibility basics (9.8), English/Spanish strings (9.9), and a widget gallery used for screenshot tests (9.10). Task 9.1 asks whether we write this toolkit or base it on an existing one.

Constraints:

- **C++ build flags:** all our C++ builds with `-std=c++17 -fno-exceptions -fno-rtti -nostdinc++` and no `libstdc++` ([`docs/12-graphics.md`](../12-graphics.md), [0009](0009-font-rendering.md), [0010](0010-image-libraries.md)). A C++ dependency must build under those flags or bring a C++ runtime with it.
- **Minimal RAM, CPU, and disk:** an idle app must use ~0% CPU (redraw only on input, timers, or animation, with damage tracking like the compositor in 8.4). `build/initramfs.cpio.gz` is ~12 MiB today, and Mesa already added several MiB ([0016](0016-mesa-gpu-build.md)).
- **What we already have:** `gfx::Canvas` (rectangles, rounded rectangles, anti-aliased lines, alpha blending, clipping), `gfx::Font` (FreeType + HarfBuzz shaping, [0009](0009-font-rendering.md)) with the Inter font, `gfx::Image` (PNG, JPEG, SVG, [0010](0010-image-libraries.md)), and `gfx::Cursor`. Pinned static builds of `libwayland-client`, `libwayland-cursor`, `libffi` ([0013](0013-client-protocol.md)) and `libxkbcommon` ([0015](0015-third-party-wayland-client.md)) already exist for `havoc`.
- **Protocol:** native apps are Wayland clients of our compositor ([0013](0013-client-protocol.md)). They get server-side decorations by default and may draw their own title bar ([0014](0014-window-decorations.md)). [0013](0013-client-protocol.md) left to 9.1 whether the native toolkit uses `libxkbcommon` to read the XKB keymap the compositor sends.
- **Look:** a consistent Windows 11-inspired look (rounded corners, Mica/Acrylic-like surfaces, Fluent-like spacing and icons) across the shell and every app, drawn with original assets.
- **Tests:** CI has no GPU; screenshot tests compare headless QEMU frames with reference images (7.12), so rendering must be deterministic in software.
- New dependencies need owner approval.

## Options considered

1. **Own retained-mode toolkit on top of `gfx` and `libwayland-client`.**
   A widget tree (`ui::Widget` with layout, paint, and event methods), a single-threaded event loop that polls the Wayland fd and `timerfd`s, and windows that paint with `gfx::Canvas` into `wl_shm` buffers and send only damaged rectangles. Keys are decoded with `libxkbcommon` from the compositor's keymap.
   *Pros:* no new dependencies; builds under our C++ flags; reuses Phase 7 drawing, text, and images, and the existing Wayland and XKB builds; the look is designed for Windows 11 from the start instead of being restyled; we control redraws and memory, so idle apps can stay at ~0% CPU and each app stays a small static binary; deterministic software rendering fits the screenshot tests; the theme engine (9.6) and animations (9.7) can also be used by the compositor and the shell.
   *Cons:* most work of all options: layout, all widgets, text editing with selection and undo, IME readiness, accessibility, and localization are written by us; we also need small own containers and string types because the C++ standard library is not available; no accessibility bridge (AT-SPI) to existing screen readers unless we write one.
2. **GTK 4 (optionally with libadwaita), themed with CSS.**
   *Pros:* complete, mature widgets, text input with IME, accessibility, and localization; Firefox (11.7) also uses GTK.
   *Cons:* C library on GLib, Cairo, Pango, fontconfig, graphene, and more, all dynamically linked; tens of MiB on disk and tens of MiB of RAM per app; the build needs `meson` and many more pinned sources; GTK 4 prefers GPU rendering; the theme can approximate Windows 11 only within GTK's CSS (libadwaita imposes the GNOME look); our C++ apps would be wrappers over a C object system.
3. **Qt 6 (Qt Widgets or Qt Quick with its Fluent style).**
   *Pros:* the most complete toolkit, with a Windows 11-like style in Qt Quick Controls, mature text input, accessibility, and translations.
   *Cons:* needs exceptions, RTTI, and `libstdc++` (breaks our C++ flags and brings a C++ runtime); very large (tens of MiB for Core, Gui, Wayland, and Quick); long builds and heavy CI caches; LGPL-3/GPL licensing with relinking duties for static builds; its look and behaviour are Qt's, not ours.
4. **Immediate-mode library (Dear ImGui or Nuklear) as the base, with our own widgets on top.**
   *Pros:* small, no dependencies (Nuklear is pure C), quick to get widgets on screen, can render with our `gfx::Canvas`.
   *Cons:* redraws the whole UI on every frame, which conflicts with damage tracking and the ~0% idle CPU goal; built for tools and debug UIs, so its text input, IME, accessibility, multi-window popups, and animated transitions are weak and would be reworked anyway; restyling it to look like Windows 11 means replacing most of its drawing.
5. **Toolkit in another language (Slint, Flutter).**
   *Pros:* Slint has a Fluent style and a software renderer; Flutter is complete and polished.
   *Cons:* both need a new toolchain (Rust, or Dart with the Flutter engine) in WSL and CI; Flutter's engine is tens of MiB and GPU-oriented; Slint's licensing (GPLv3, royalty-free with attribution, or commercial) needs owner review; both break the one-language (C++) stack for apps.

## Decision

**Build our own retained-mode toolkit** (option 1), as a static library `src/ui/` (`libui.a`, namespace `ui`), on top of `gfx` (`Canvas`, `Font`, `Image`, `Cursor`), `libwayland-client`, and `libxkbcommon` (already pinned, so no new dependency). Windows paint in software into `wl_shm` buffers with damage tracking; a GPU path (EGL on `dmabuf`) can come later behind the same paint interface without changing widgets. Native windows use server-side decorations by default and draw their own title bar only where an app needs it (tabs in the title bar).

Third-party apps (Firefox, `havoc`) keep their own toolkits and look; matching their look is not a goal.

## Consequences

- 9.2 adds `src/ui/` to the `Makefile` as a static library with its own unit tests, plus a minimal set of internal helpers (growable array, string, callback) because the C++ standard library is not available; they stay small and are documented in `docs/14-ui-toolkit.md` (9.11).
- Keyboard input in native apps uses `libxkbcommon` with the keymap from the compositor, the same path as `havoc`, so key handling matches third-party apps; the compositor keeps its own engine ([0011](0011-keyboard-layout-mapping.md)).
- The toolkit's theme tokens, easing curves, and drawing helpers (9.6, 9.7) are written so the compositor can reuse them (title bars from [0014](0014-window-decorations.md), open/close animations).
- Screen reader support is out of scope for Phase 9; 9.8 covers keyboard navigation, focus indicators, high contrast, and text scaling. An AT-SPI bridge (which needs D-Bus, see 12.2) is a later decision.
- Text input (9.5) is designed so an input method can be added later through `zwp_text_input_v3`, which the compositor does not implement yet.
- The widget gallery (9.10) becomes the main regression test: screenshot tests in light and dark themes, at 100% and 200% scale.
