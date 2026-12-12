# Architecture Decision Records

Each file in this directory records one significant decision: what was decided, the options considered, and why. They let anyone (human or AI agent) understand past choices before changing them.

## How to add one

1. Copy [`0000-template.md`](0000-template.md) to `NNNN-short-title.md`, using the next free number.
2. Fill it in. Use **Proposed** while the choice is open and **Accepted** once the project owner agrees.
3. Add it to the index below in the same commit.
4. Never rewrite an accepted decision to mean something else: write a new record and mark the old one **Superseded by** it.

Roadmap tasks marked **[DECISION]** in [`ROADMAP.md`](../../ROADMAP.md) must produce a record here before the work starts.

## Index

| # | Decision | Status |
| :--- | :--- | :--- |
| [0001](0001-use-linux-kernel.md) | Use the official Linux kernel instead of writing our own | Accepted |
| [0002](0002-service-model.md) | Service definition model for PID 1 supervisor | Accepted |
| [0003](0003-c-library.md) | C library for static user-space binaries (`musl`) | Accepted |
| [0004](0004-core-utilities.md) | Core utilities strategy (own minimal C programs) | Accepted |
| [0005](0005-filesystem-hierarchy.md) | Root filesystem hierarchy | Accepted |
| [0006](0006-swap-vs-zram.md) | Memory overcommit strategy (Swap vs zram) | Accepted |
| [0007](0007-dhcp-client.md) | DHCP client implementation (own minimal DHCPv4 client) | Accepted |
| [0008](0008-tls-library.md) | TLS library for HTTPS (`mbedTLS` 3.6 LTS) | Accepted |
| [0009](0009-font-rendering.md) | Font rendering (`FreeType` + `HarfBuzz`) and default UI font (Inter) | Accepted |
| [0010](0010-image-libraries.md) | Image loading libraries (`zlib`, `libpng`, `libjpeg`, `plutosvg`/`plutovg`) | Accepted |
| [0011](0011-keyboard-layout-mapping.md) | Keyboard layout mapping for evdev (own engine reusing `/usr/share/keymaps/*.map`) | Accepted |
| [0012](0012-gpu-acceleration.md) | GPU acceleration (software now; Mesa EGL + GLES backend in 8.14, software fallback) | Accepted |
| [0013](0013-client-protocol.md) | Compositor client protocol (Wayland on `libwayland-server`, own compositor) | Accepted |
| [0014](0014-window-decorations.md) | Window decorations (SSD by default via `xdg-decoration`, with full CSD support) | Accepted |
| [0015](0015-third-party-wayland-client.md) | Third-party Wayland client (`havoc` + `libxkbcommon`, static `musl`) | Accepted |
| [0016](0016-mesa-gpu-build.md) | Mesa GPU build, dynamic linking, and CI testing (follow-up to 0012 for 8.14) | Accepted |
| [0017](0017-ui-toolkit.md) | UI toolkit (own retained-mode toolkit on `gfx`, `libwayland-client` and `libxkbcommon`) | Accepted |
| [0018](0018-virtual-desktops.md) | Virtual desktops in 1.0 (`ext-workspace-v1`, `zbrisa_shell_v1`, and Task View) | Accepted |
| [0019](0019-system-shell.md) | System shell: GNU bash as `/bin/bash` and `/bin/sh` (replaces the own shell) | Accepted |
| [0020](0020-settings-live-sync.md) | Live synchronization between Settings, `desktop-shell`, and `compositor` | Accepted |
