# 0014: Window decorations (Server-Side vs Client-Side)

- **Status:** Accepted
- **Date:** 2026-11-28
- **Roadmap task:** 8.6

## Context

Task 8.6 adds window management (`xdg-shell` toplevels: move, resize, minimize, maximize, fullscreen, close, and z-order) to WinLinux's Wayland compositor ([ADR 0013](0013-client-protocol.md)). In Wayland, window frames (titlebar, title text, minimize/maximize/close buttons, and resize borders) can be drawn either by the compositor (**server-side decorations**, SSD, negotiated via `zxdg_decoration_manager_v1`) or by each client (**client-side decorations**, CSD).

Constraints:

- **Windows 11-inspired desktop:** native apps should have a consistent visual language, while rich apps (such as File Explorer, Terminal, and browsers with tabs in the titlebar) will eventually draw custom header bars in Phase 9–11.
- **Third-party Linux apps:** Qt, SDL, and simple Wayland clients rely on `xdg-decoration` SSD when available to avoid shipping their own window chrome, whereas GTK and Firefox always draw CSD and ignore or decline SSD.
- **Minimal RAM/CPU and ADR 0012 GPU seam:** any compositor-drawn chrome must respect incremental damage tracking (~0% idle CPU) and go through `comp::Output` textures/primitives rather than drawing directly into scanout memory, so it works unchanged with the Mesa EGL/GLES2 backend in 8.14.
- **Zero new dependencies:** `xdg-decoration-unstable-v1.xml` is already staged in `build/wayland/share/wayland-protocols/`, and `gfx::Font` (FreeType + HarfBuzz + Inter, [ADR 0009](0009-font-rendering.md)) is already built into the repository.

## Options considered

1. **Server-side decorations (SSD) by default via `zxdg_decoration_manager_v1`, with full CSD support.**
   The compositor advertises `zxdg_decoration_manager_v1` and configures `SERVER_SIDE` by default when a client negotiates decorations without requesting `CLIENT_SIDE`. Clients that explicitly request `CLIENT_SIDE` or do not bind `zxdg_decoration_manager_v1` (GTK, Firefox, future custom-titlebar native apps) draw their own decorations and use `xdg_toplevel.move` / `xdg_toplevel.resize` (plus `Alt+drag`) for interactive window management. SSD titlebars are rasterized into a cached per-window `SurfaceTexture` and updated only when width, title, focus, or button hover state changes.
   *Pros:* consistent Windows 11-style titlebars and working move/resize/minimize/maximize/close controls out of the box for every minimal and SSD-capable third-party client; full compatibility with CSD-only toolkits (GTK, Firefox) and future native tabs-in-titlebar apps; zero new dependencies; texture-cached chrome fits ADR 0012 cleanly.
   *Cons:* links `src/gfx/text.cpp` (FreeType + HarfBuzz) into `/bin/compositor` (~300 KiB static binary growth) to render titlebar text.
2. **Client-side decorations (CSD) only.**
   The compositor never draws window frames; every client is responsible for its own titlebar, buttons, and resize borders.
   *Pros:* smallest compositor binary; no font rendering in the compositor.
   *Cons:* minimal clients and third-party apps expecting SSD (SDL, simple Wayland demos, Qt without heavy CSD themes) appear borderless with no titlebar or close button; inconsistent look across apps.
3. **Force SSD on every client.**
   *Cons:* violates the `xdg-decoration` protocol for clients that do not bind it; GTK and Firefox still draw CSD, resulting in ugly double titlebars. Rejected.

## Decision

Adopt **server-side decorations (SSD) by default via `zxdg_decoration_manager_v1` (`SERVER_SIDE`), while honoring `CLIENT_SIDE` (CSD)** whenever a client requests it or does not bind the decoration protocol (option 1).

## Consequences

- `src/compositor/decoration.{hpp,cpp}` renders Windows 11-inspired SSD titlebars (32 px titlebar with active/inactive state, Inter title text, vector minimize/maximize/close buttons with hover feedback, and 1 px frame border) into a cached `SurfaceTexture` uploaded via `comp::Output`, staying fully compatible with damage tracking (8.4) and future GPU composition (8.14).
- `/bin/compositor` links `src/gfx/text.cpp` (`libfreetype.a` + `libharfbuzz.a`, already built by `scripts/build-text-deps.sh`); no new external dependencies are added.
- Clients using CSD (GTK, Firefox, or future Phase 9 native apps with custom titlebars) receive `CLIENT_SIDE` mode (or omit `xdg-decoration`) and manage interactive move/resize through `xdg_toplevel.move` / `xdg_toplevel.resize` and compositor `Alt+drag`.
