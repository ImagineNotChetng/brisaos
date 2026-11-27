# 0013: Client protocol for the compositor

- **Status:** Accepted
- **Date:** 2026-11-27
- **Roadmap task:** 8.1

## Context

Phase 8 builds the compositor: one process that owns DRM/KMS and `evdev` input (8.2) and draws client windows (8.3, 8.4). Clients need a protocol to connect over a Unix socket, share buffers, receive input, and describe windows, popups, and menus (8.5–8.9). Task 8.1 asks whether that protocol is Wayland or our own.

Constraints:

- **Third-party apps:** the roadmap expects existing Linux software: a third-party client in 8.11, Firefox in 11.7, and later toolkits such as GTK and Qt and Wine. These apps talk only X11 or Wayland to a display server. Firefox, GTK 3/4, Qt 5/6, SDL2/3, and Wine (its Wayland driver) all run as native Wayland clients.
- **Own stack:** the graphics foundation (Phase 7, [`docs/12-graphics.md`](../12-graphics.md)) already does DRM/KMS without `libdrm`, `evdev` input with our keymap engine ([0011](0011-keyboard-layout-mapping.md)), and software drawing with `gfx::Canvas`. The compositor reuses them instead of replacing them.
- **GPU later:** [0012](0012-gpu-acceleration.md) adds Mesa EGL + GLES on GBM in 8.14. GPU clients then need dmabuf buffer sharing, and Mesa's EGL needs a window system platform for clients (it has one for Wayland, none for a custom protocol).
- **Minimal RAM, CPU, and disk** is a project goal; native programs are static `musl` binaries ([0003](0003-c-library.md)); new dependencies need owner approval; CI has no GPU.
- **Windows 11-inspired desktop:** the taskbar, Start menu, notifications, snap layouts, and Alt+Tab (Phase 10) need things core protocols do not give ordinary clients: anchored panels, a list of open windows, and window activation.

## Options considered

1. **Wayland, own compositor on top of `libwayland-server`.**
   The reference C library (MIT, ~10 source files) handles the wire format, object IDs, file-descriptor passing, and the event loop; `wayland-scanner` generates C bindings from the protocol XML files. We implement the protocols ourselves in the compositor: core (`wl_compositor`, `wl_shm`, `wl_seat`, `wl_output`, `wl_data_device_manager`, `wl_subcompositor`), `xdg-shell`, and later `linux-dmabuf-v1`, `xdg-decoration`, `fractional-scale-v1`/`viewporter` (HiDPI, 8.8), plus desktop extensions for Phase 10 (`wlr-layer-shell`, `ext-foreign-toplevel-list`, or our own XML protocol).
   *Pros:* existing apps and toolkits run unmodified (8.11, 11.7); Mesa's Wayland EGL platform works for GPU clients in 8.14; protocol design is already solved (buffer release, frame callbacks, popup positioning, serials for focus and grabs), which avoids redesigning it in 8.3–8.9; `libwayland-server` links statically and is small (~100 KiB); our native toolkit (Phase 9) uses `libwayland-client`, so native and third-party apps share one code path; custom needs are covered by extra XML protocols.
   *Cons:* adds `libwayland` and its dependency `libffi` (static, built with `musl-gcc`), plus `libexpat` on the build host for `wayland-scanner`; Wayland's `wl_keyboard.keymap` requires an XKB text keymap, which our `.map` engine does not produce (see Consequences); toolkits expect a certain set of protocols and behaviours, which makes the compositor more work than a minimal custom server; third-party apps still need dynamic linking and their own libraries (GTK, Qt, fontconfig, …).
2. **Wayland on top of `wlroots` (or a similar compositor library such as Louvre).**
   *Pros:* most protocols come already implemented, so a working compositor is much faster to write.
   *Cons:* `wlroots` requires `libdrm`, `libinput`, `libxkbcommon`, `pixman`, `libseat`/`libudev`, and usually EGL/GLES, which duplicates and replaces the DRM, input, and keymap layers we built in Phase 7 and goes against [0011](0011-keyboard-layout-mapping.md) and [0012](0012-gpu-acceleration.md) (software stays the fallback); `meson`/`ninja` are needed immediately; the API breaks between releases; much bigger image and memory use; less control over the Windows 11-style window management.
3. **Wayland with our own wire implementation (no `libwayland`).**
   *Pros:* no `libffi` or `libexpat`; full control of the code.
   *Cons:* reimplements a library that is already small, stable, and statically linkable; we would carry bugs in subtle areas (fd passing, object lifetime, protocol error handling) that toolkits rely on; clients still use the real `libwayland-client`, so any incompatibility breaks third-party apps.
4. **Custom protocol designed for WinLinux.**
   *Pros:* smallest possible server; no dependencies; can be shaped around Windows 11 concepts (server-side decorations, snap layouts, taskbar integration) from the start.
   *Cons:* no existing app runs without being ported, so 8.11 and 11.7 (Firefox) are impossible, and so are GTK, Qt, SDL, and Wine apps, unless we also write an X11 or Wayland translation layer later (more work than Wayland now); Mesa has no EGL platform for it, so GPU clients in 8.14 need our own buffer and synchronization design; we must design and debug popups, focus, clipboard, and drag and drop ourselves.
5. **X11 (Xorg or our own X server).**
   *Pros:* the widest legacy app support.
   *Cons:* old, huge protocol; Xorg is large and needs many libraries; its model (global input, any client can read others' windows) conflicts with the security goals of Phase 13; the toolkits we care about all run on Wayland. Rejected.

## Decision

**Wayland, with our own compositor on top of `libwayland-server`** (option 1). The compositor keeps the Phase 7 DRM/KMS, `evdev`, keymap, and `gfx::Canvas` layers and implements the Wayland protocols itself; WinLinux-specific needs (taskbar, Start menu, notifications) are added as extra Wayland protocols, reusing existing ones such as `wlr-layer-shell` and `ext-foreign-toplevel-list` where they fit before writing our own. Native apps (Phase 9 toolkit) are Wayland clients too.

Not in scope for now: XWayland (X11 apps), and protocols that no planned client needs yet. They are revisited when a needed app requires them.

## Consequences

- New dependencies, to be approved: `libwayland` (MIT; `libwayland-server` for the compositor, `libwayland-client` for native apps) and `libffi` (MIT), both pinned with checksums and built statically with `musl-gcc` by a script like `scripts/build-text-deps.sh`; `wayland-protocols` (MIT, XML only). The host build of `wayland-scanner` needs `libexpat1-dev` in WSL and CI. `libwayland` officially builds only with `meson`; 8.2 either compiles its few C files directly (as for FreeType/HarfBuzz) or brings `meson`/`ninja` in earlier than 8.14.
- Keyboard: Wayland clients interpret keys with `libxkbcommon` and need an XKB keymap from the compositor. The compositor keeps our engine ([0011](0011-keyboard-layout-mapping.md)) for its own shortcuts and generates an equivalent XKB text keymap from `/usr/share/keymaps/*.map` and `/etc/keymap` for clients, so the compositor itself does not need `libxkbcommon`. Clients that link `libxkbcommon` (third-party apps, possibly our toolkit) bring it with them; whether the native toolkit uses it is decided in 9.1.
- 8.2 opens a socket under `$XDG_RUNTIME_DIR` (`wayland-0`), so the session needs a runtime directory (created by init or the compositor service until 12.1 adds users).
- 8.3 implements `wl_shm` first, then `linux-dmabuf-v1` for 8.14, which also gives Mesa's Wayland EGL platform for GPU clients.
- 8.6 picks decorations among `xdg-decoration` (server side) and client-side decorations; toolkits such as GTK draw their own, so the compositor must handle both.
- 8.11 needs a third-party client, which brings the first dynamically linked program (or a statically built small Wayland client); this is decided when 8.11 starts, and the dynamic loader layout must stay compatible with [0012](0012-gpu-acceleration.md).
- Compatibility tests: each new protocol gets a test client in CI (headless QEMU with screenshots, as in 7.12), so toolkit-visible behaviour does not regress.
