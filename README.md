<p align="center">
  <img src="share/icons/brisa-logo.png" alt="BrisaOS Logo" width="96" />
</p>

<h1 align="center">BrisaOS</h1>

<p align="center">
  A lightweight, open-source x86_64 operating system built on the official <strong>Linux kernel</strong> with a fully custom <strong>C and C++17</strong> user space and a <strong>Windows 11-inspired</strong> desktop experience.
</p>

<p align="center">
  <a href="https://github.com/brisaos/brisaos/actions/workflows/ci.yml"><img src="https://github.com/brisaos/brisaos/actions/workflows/ci.yml/badge.svg" alt="CI" /></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/License-MIT-blue.svg" alt="License: MIT" /></a>
  <a href="ROADMAP.md"><img src="https://img.shields.io/badge/Status-Pre--1.0%20(Phase%2011)-0ea5e9.svg" alt="Status: Pre-1.0 (Phase 11)" /></a>
</p>

---

> **Project status:** BrisaOS is **pre-1.0** and under active development (Phases 0–10 complete; Phase 11 core applications underway). It boots and runs in QEMU and on host Wayland (for individual apps). Do not use it on production machines yet.

## Preview

Rendered by BrisaOS's own Wayland compositor and native C++17 UI toolkit (`libui.a`) with Light, Dark, and High Contrast themes, Mica/Acrylic translucency, HiDPI scaling, and English/Spanish localization:

| Dark Theme | Light Theme |
| :---: | :---: |
| ![BrisaOS UI Gallery Dark](tests/screenshots/ui_gallery_dark_100.png) | ![BrisaOS UI Gallery Light](tests/screenshots/ui_gallery_light_100.png) |

## Goals

- **Familiar Desktop Workflow:** A clean **Windows 11-inspired** desktop (centered taskbar, Start menu, snap layouts, Quick Settings, virtual desktops, native Fluent-style apps) using original, freely redistributable artwork.
- **Minimal Footprint, Zero Bloat:** Static `musl` user-space binaries, `-fno-exceptions -fno-rtti -nostdinc++` C++17, damage-tracked Wayland composition (~0% idle CPU), and an initramfs of ~13.5 MiB.
- **Open & Documented Architecture:** Every layer above the Linux kernel is built step by step, verified by automated unit, boot, and screenshot tests in CI, and documented in [`docs/`](docs/) with Architecture Decision Records in [`docs/decisions/`](docs/decisions/README.md).

## What Works Today

- **Kernel & Init (`init/`):** Linux `6.18.65` with a minimal x86_64 config; custom C `PID 1` that mounts virtual filesystems, reaps orphans, supervises services from `/etc/services.d/`, handles signals and clean shutdown, boots from a GPT ext4 disk image (`switch_root`, `fsck`, `/etc/fstab`), configures zram and RTC, and rotates persistent logs in `/var/log`.
- **Shell & Core Utilities (`src/utils/`):** GNU bash `5.3` as `/bin/bash` and `/bin/sh`, plus standalone static `musl` utilities (`ls`, `cat`, `cp`, `mv`, `rm`, `grep`, `ps`, `kill`, `free`, `df`, `mount`, `dmesg`, `ip`, `ping`, `fetch`, `fwctl`, `notify-send`, and more).
- **Devices & Networking (`src/devd/`, `src/net/`):** `devd` hotplug daemon listening on kernel uevents (device nodes, symlinks, module autoload via `modalias`, USB automount); DHCPv4 client, DNS resolution, `netd`/`netctl`, HTTPS via `mbedTLS`, and default-deny incoming `nftables` firewall.
- **Graphics & Wayland Compositor (`src/gfx/`, `src/compositor/`):** Direct DRM/KMS and `evdev` input; 2D canvas with `FreeType` + `HarfBuzz` text shaping and PNG/JPEG/SVG loading; Wayland compositor with `xdg-shell`, `wlr-layer-shell`, server-side & client-side decorations, damage tracking, multi-monitor, fractional HiDPI scaling, session lock, virtual desktops, and optional Mesa GBM/EGL/GLES2 GPU acceleration (`virtio-gpu-gl`) with automatic software fallback.
- **UI Toolkit & Desktop Shell (`src/ui/`, `src/desktop/`):** Retained-mode C++17 toolkit (`libui.a`) with 16+ widgets, animations, keyboard accessibility, and i18n (`en`/`es`); `desktop-shell` with wallpaper, centered taskbar, Start menu, app registry (`.app`), `Alt+Tab`, window snap layouts, toast notifications & Notification Center, Quick Settings, Lock screen, and Task View (`Win+Tab`).
- **Core Native Applications (companion repos):** Built against `libui.a` in separate repositories under [`github.com/brisaos`](https://github.com/brisaos):
  - [`brisaos/terminal`](https://github.com/brisaos/terminal) — VT100/xterm PTY terminal emulator (task `11.1`)
  - [`brisaos/explorer`](https://github.com/brisaos/explorer) — Dual-pane file explorer (task `11.2`)
  - [`brisaos/settings`](https://github.com/brisaos/settings) — Unified Fluent Settings app with live `inotify` sync (task `11.3`)
  - [`brisaos/text-editor`](https://github.com/brisaos/text-editor) — Multi-tab UTF-8 Notepad with syntax highlighting (task `11.4`)

## Quick Start

BrisaOS builds and runs on **Linux (x86_64)** or **Windows WSL2** (Ubuntu 24.04 is the reference environment used by CI).

### 1. Install build dependencies (Ubuntu / Debian)

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential musl-tools flex bison bc libelf-dev libssl-dev libexpat1-dev cpio qemu-system-x86 \
  dosfstools e2fsck-static e2fsprogs tzdata ca-certificates bzip2 openssl \
  meson ninja-build pkg-config python3-mako python3-yaml curl git python3
```

> **Tip:** Hardware virtualization (`/dev/kvm`) makes QEMU much faster, but it is optional — `scripts/run-qemu.sh` automatically falls back to software emulation when `/dev/kvm` is unavailable.

### 2. Clone, build, and boot in QEMU

```bash
git clone https://github.com/brisaos/brisaos.git
cd brisaos

make kernel       # Downloads, verifies, and builds Linux 6.18.65 + modules (takes a few minutes once)
make              # Builds pinned third-party libraries and packages build/initramfs.cpio.gz
make run          # Boots BrisaOS in a QEMU graphical window
```

Other common targets:

```bash
make run-serial        # Boot headless on the serial console (exit QEMU with Ctrl+A, X)
make disk              # Build a persistent GPT disk image (EFI + ext4 root) -> build/brisa.img
make run-disk          # Boot from the persistent disk image in a QEMU window
make run-disk-serial   # Boot from the disk image on the serial console
```

### 3. Run BrisaOS apps directly on your host desktop (no QEMU)

If you are on a Linux Wayland desktop or Windows 11 WSLg, you can compile and run BrisaOS Wayland apps directly on the host for fast UI iteration:

```bash
make list-apps
make run-app APP=ui-gallery ARGS="--theme dark"
```

### 4. Optional: include companion core apps

This repository builds and passes all OS tests standalone. To bundle the Phase 11 companion apps into the OS image (or run them with `make run-app`), clone any of them into `../brisa-apps/<app>` (or `./apps/<app>`):

```bash
mkdir -p ../brisa-apps
git clone https://github.com/brisaos/terminal.git ../brisa-apps/terminal
git clone https://github.com/brisaos/explorer.git ../brisa-apps/explorer
git clone https://github.com/brisaos/settings.git ../brisa-apps/settings
git clone https://github.com/brisaos/text-editor.git ../brisa-apps/text-editor
make
```

### 5. Run checks and tests

```bash
make check             # Static analysis with GCC -fanalyzer (-Wall -Wextra -Werror)
make unit-test         # Fast host-side C and C++ unit tests
make screenshot-test   # Headless QEMU screenshot regression tests
make test              # Full suite: unit tests + all headless QEMU boot & integration tests
```

## Repository Structure

| Path | Contents |
| :--- | :--- |
| `init/` | `PID 1` in C (`init.c`, service supervisor, root device mount, fstab, persistent logs, zram, RTC) |
| `src/utils/` | Standalone static `musl` core utilities installed to `/bin` and `/sbin` |
| `src/devd/` | Device manager daemon (`/sbin/devd`): uevents, `/dev` nodes, permissions, symlinks, USB automount |
| `src/net/` | Networking in C: netlink, DHCPv4 client, `netd`/`netctl`, HTTP/TLS `fetch`, `nftables` `fwctl` |
| `src/gfx/` | DRM/KMS and `evdev` (C), 2D canvas, text shaping, image loading, cursor (C++) |
| `src/compositor/` | Wayland compositor (C++17): DRM/GBM outputs, `xdg-shell`, `wlr-layer-shell`, snapping, workspaces |
| `src/ui/` | Native C++17 UI toolkit (`libui.a`) and `ui-gallery` |
| `src/desktop/` | Desktop shell (`/bin/desktop-shell`): wallpaper, taskbar, Start menu, notifications, Quick Settings, Lock screen, Task View |
| `protocols/` | Wayland protocol XML (`brisa-shell-v1`, `wlr-layer-shell-unstable-v1`) |
| `etc/` | Base system configuration (`/etc/hostname`, `fstab`, `devd.rules`, `services.d/`, ...) |
| `share/` | Read-only data installed to `/usr/share` (keymaps, original PNG icons, `.lang` locales, SVG wallpapers, `.app` descriptors) |
| `kernel/` | Saved Linux kernel configuration (`minimal.config`) |
| `scripts/` | Build scripts for the kernel, third-party dependencies, images, QEMU runner, and automated tests |
| `tests/` | Host-side C/C++ unit tests and reference screenshots (`tests/screenshots/`) |
| `docs/` | Numbered technical documentation and Architecture Decision Records (`docs/decisions/`) |

## Documentation

- [Roadmap to 1.0](ROADMAP.md) — Phases, milestones, and exact "Done when" criteria for every task
- [Architecture Decision Records](docs/decisions/README.md) — Why each library, protocol, and design was chosen
- [Known and Resolved Bugs](BUGS.md) — Development bug log
- Component guides:
  - [`01-architecture.md`](docs/01-architecture.md) — Operating System Architecture Overview
  - [`02-kernel-build.md`](docs/02-kernel-build.md) — Linux Kernel Configuration and Build
  - [`03-init-pid1.md`](docs/03-init-pid1.md) — First User-Space Program (`/init` - PID 1)
  - [`04-initramfs-and-qemu.md`](docs/04-initramfs-and-qemu.md) — Initial RAM Filesystem (`initramfs`) and QEMU Booting
  - [`05-virtual-filesystems.md`](docs/05-virtual-filesystems.md) — Virtual Kernel Filesystems (`/proc`, `/sys`, `/dev`)
  - [`06-interactive-shell.md`](docs/06-interactive-shell.md) — Command Shell (`/bin/bash`, `/bin/sh`)
  - [`07-init-services.md`](docs/07-init-services.md) — Robust Init (`PID 1`) and Service Supervision
  - [`08-core-utilities.md`](docs/08-core-utilities.md) — Core Utilities (`/bin`)
  - [`09-filesystem-layout.md`](docs/09-filesystem-layout.md) — Root Filesystem Hierarchy
  - [`10-devices.md`](docs/10-devices.md) — Devices and Hardware
  - [`11-networking.md`](docs/11-networking.md) — Networking
  - [`12-graphics.md`](docs/12-graphics.md) — Graphics Foundation
  - [`13-compositor.md`](docs/13-compositor.md) — Compositor & Window System
  - [`14-ui-toolkit.md`](docs/14-ui-toolkit.md) — UI Toolkit (`libui.a`)
  - [`15-desktop-shell.md`](docs/15-desktop-shell.md) — Desktop Shell (`/bin/desktop-shell`)
  - [`16-apps.md`](docs/16-apps.md) — Core Native Applications (`brisa-apps/*`)

## Contributing

Contributions are welcome! Please read **[`CONTRIBUTING.md`](CONTRIBUTING.md)** to get set up, pick a task from [`ROADMAP.md`](ROADMAP.md) or [`BUGS.md`](BUGS.md), follow our C/C++ coding rules, and open your first pull request.

- Looking for what to build next? Check unchecked tasks in **Phase 11** (`11.5` Task Manager, `11.6` Image Viewer, `11.7` Web Browser `[DECISION]`) and **Phase 12** (System Services) in [`ROADMAP.md`](ROADMAP.md), or browse open [issues](https://github.com/brisaos/brisaos/issues).
- Using an AI coding agent? See [`AGENTS.md`](AGENTS.md) for agent-specific instructions and verification rules.
- Security issues should be reported privately — see [`SECURITY.md`](SECURITY.md).
- Community expectations are covered in [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md).

## License

BrisaOS source code, icons, and wallpapers are licensed under the **MIT License** — see [`LICENSE`](LICENSE).

Third-party components built or packaged into BrisaOS images (including the Linux kernel, GNU bash, musl, Mesa, Wayland, FreeType, HarfBuzz, mbedTLS, and fonts) retain their own open-source licenses; see [`THIRD_PARTY_LICENSES.md`](THIRD_PARTY_LICENSES.md).

BrisaOS is an independent open-source project and is not affiliated with, endorsed by, or sponsored by Microsoft. No proprietary Windows fonts, icons, artwork, or binaries are included.
