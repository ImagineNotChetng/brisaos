# 0015: Third-party Wayland client and linking strategy

- **Status:** Accepted
- **Date:** 2026-12-05
- **Roadmap task:** 8.11

## Context

Roadmap task 8.11 asks us to run a real, unmodified third-party Wayland client (such as a terminal emulator or a demo from an existing toolkit) against WinLinux's compositor ([ADR 0013](0013-client-protocol.md)). Running an external client validates our compositor's Wayland wire behavior, `wl_shm` buffer handling, `xdg-shell` lifecycle, `xdg-decoration` SSD negotiation ([ADR 0014](0014-window-decorations.md)), `viewporter` / `fractional-scale-v1` HiDPI support, and generated XKB keymaps against upstream `libxkbcommon`.

[ADR 0013](0013-client-protocol.md) deferred choosing between a statically linked small Wayland client and introducing dynamic linking (`ld-musl-x86_64.so.1`) early, while [ADR 0012](0012-gpu-acceleration.md) scheduled dynamic linking and `meson`/`ninja` for task 8.14 (Mesa GPU composition).

Constraints:

- **Zero unnecessary bloat:** `initramfs.cpio.gz` stays small and deterministic, and all current binaries are static `musl` executables ([ADR 0003](0003-c-library.md)).
- **Real protocol exercise:** the client should exercise window management, keyboard input via `libxkbcommon` (validating our generated XKB keymap), pointer input, SSD decorations, and fractional scaling — not only a bare `wl_shm` rectangle.
- **Reproducible, minimal build tooling:** pinned SHA-256-verified source archives cached in CI without adding extra host packages when existing tools (`musl-gcc`, `bison`, `wayland-scanner`) suffice.
- **Permissive licensing:** MIT or equivalent open-source licenses compatible with redistribution.

## Options considered

1. **`havoc` (minimal Wayland terminal emulator, MIT) + `libxkbcommon` (MIT) + `libwayland-cursor` (from our pinned `wayland` archive), statically linked with `musl`.**
   *Pros:* real interactive third-party Wayland terminal that runs `/bin/sh` over a PTY (`/dev/pts/*`) with an embedded bitmap font (`fallback.h`), exercising `wl_compositor`, `wl_shm` (`ARGB8888`), `xdg-shell`, `xdg-decoration-unstable-v1`, `viewporter`, `fractional-scale-v1`, `wl_seat` + `wl_pointer` + `wl_keyboard`, and real upstream `libxkbcommon` parsing of our compositor's generated XKB keymap; tiny footprint (~95 KiB `havoc` tarball, ~1.2 MiB `libxkbcommon` tarball, ~300–500 KiB static binary); compiles cleanly with `musl-gcc` and `bison` (already installed in WSL and CI) with zero new CI host tools; keeps WinLinux all-static until 8.14 introduces `ld-musl-x86_64.so.1` and Mesa shared libraries.
   *Cons:* defers testing the dynamic loader (`ld-musl-x86_64.so.1`) layout until 8.14; adds two pinned upstream archives (`libxkbcommon` and `havoc`) and a CI cache step.
2. **`havoc` + `libxkbcommon`, dynamically linked with `ld-musl-x86_64.so.1` and `.so` libraries under `/lib`.**
   *Pros:* exercises the dynamic loader layout ahead of 8.14.
   *Cons:* pulls dynamic-linker packaging, `.so` versioning/sonames, and shared builds of `libffi`/`libwayland`/`libxkbcommon` into 8.11 before 8.14's dedicated dynamic-linking ADR is finalized.
3. **`weston-simple-shm` (from upstream Weston, MIT), statically linked.**
   *Pros:* zero new libraries beyond `libwayland-client.a` already in the repository.
   *Cons:* only exercises `wl_shm` and basic `xdg-shell`; does not validate `wl_seat`, `libxkbcommon` XKB keymap parsing, `xdg-decoration`, or interactive input.
4. **Heavier third-party client (`foot` terminal, SDL2, or GTK demo).**
   *Cons:* pulls in large dependency trees (`pixman`, `fcft`, `fontconfig`, `utf8proc`, `glib`, `cairo`, `pango`, dynamic linking, `meson`/`ninja`) far beyond what 8.11 needs.

## Decision

Build and ship **`havoc` (pinned upstream `ii8/havoc`, MIT) statically linked with `musl` against `libxkbcommon` (1.13.2, MIT, X11 disabled), `libwayland-client`, `libwayland-cursor`, and `libffi`** (option 1), keeping dynamic linking (`ld-musl-x86_64.so.1`) deferred to task 8.14 per [ADR 0012](0012-gpu-acceleration.md).

## Consequences

- `scripts/build-wayland.sh` additionally builds `build/wayland/lib/libwayland-cursor.a` and installs `wayland-cursor.h` from the already-pinned `wayland-1.26.0.tar.xz` archive.
- `scripts/build-havoc.sh` downloads and SHA-256-verifies pinned `libxkbcommon` (1.13.2) and `havoc` archives, compiles static `libxkbcommon.a` (X11/xkbregistry disabled, using host `bison` already installed in WSL and CI) into `build/xkbcommon/`, and builds static `/bin/havoc` into `build/havoc` (packaged into both initramfs and disk image).
- CI (`.github/workflows/ci.yml`) caches `~/.cache/winlinux-clients`, `build/xkbcommon`, and `build/havoc` without installing any new host build tools.
- `build/xkbcommon/` is also available for host unit tests validating our compositor's generated XKB keymaps directly through upstream `libxkbcommon`.
- Any compositor protocol or XKB incompatibilities uncovered by running unmodified `havoc` are fixed directly in `src/compositor/`.
