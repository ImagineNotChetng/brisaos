# Third-Party Licenses and Attributions

BrisaOS's own source code, documentation, icons ([`share/icons/LICENSE.txt`](share/icons/LICENSE.txt)), and wallpapers ([`share/wallpapers/LICENSE.txt`](share/wallpapers/LICENSE.txt)) are licensed under the **MIT License** (see [`LICENSE`](LICENSE)).

BrisaOS also downloads, builds, and packages several third-party open-source components to produce bootable images. Every upstream archive is pinned by version and verified by SHA-256 checksum in `scripts/build-*.sh`.

## Standalone System Components

These programs are shipped as separate binaries or kernel images alongside BrisaOS user space (not linked into BrisaOS's own C/C++ executables):

| Component | Pinned Version | License | Build Script / Reference |
| :--- | :--- | :--- | :--- |
| Linux kernel | `6.18.65` | `GPL-2.0-only` | [`scripts/build-kernel.sh`](scripts/build-kernel.sh), [ADR 0001](docs/decisions/0001-use-linux-kernel.md) |
| GNU bash | `5.3` (p20) | `GPL-3.0-or-later` | [`scripts/build-bash.sh`](scripts/build-bash.sh), [ADR 0019](docs/decisions/0019-system-shell.md) (ships `/usr/share/licenses/bash/COPYING` in every image) |
| e2fsprogs (`e2fsck`) | host `e2fsck-static` | `GPL-2.0-or-later` | [`scripts/build-disk.sh`](scripts/build-disk.sh) |
| havoc (Wayland terminal) | `ae9d676b8a16` | `MIT` | [`scripts/build-havoc.sh`](scripts/build-havoc.sh), [ADR 0015](docs/decisions/0015-third-party-wayland-client.md) |

## Libraries Linked Into BrisaOS Binaries

| Component | Pinned Version | License | Build Script / Reference |
| :--- | :--- | :--- | :--- |
| musl libc | host `musl-tools` | `MIT` | [ADR 0003](docs/decisions/0003-c-library.md) |
| mbedTLS | `3.6.8` | `Apache-2.0 OR GPL-2.0-or-later` | [`scripts/build-mbedtls.sh`](scripts/build-mbedtls.sh), [ADR 0008](docs/decisions/0008-tls-library.md) |
| FreeType | `2.14.3` | `FTL OR GPL-2.0-or-later` | [`scripts/build-text-deps.sh`](scripts/build-text-deps.sh), [ADR 0009](docs/decisions/0009-font-rendering.md) |
| HarfBuzz | `15.2.0` | `MIT` | [`scripts/build-text-deps.sh`](scripts/build-text-deps.sh), [ADR 0009](docs/decisions/0009-font-rendering.md) |
| zlib | `1.4` | `Zlib` | [`scripts/build-image-libs.sh`](scripts/build-image-libs.sh), [`scripts/build-mesa.sh`](scripts/build-mesa.sh) |
| libpng | `1.6.59` | `libpng-2.0` | [`scripts/build-image-libs.sh`](scripts/build-image-libs.sh), [ADR 0010](docs/decisions/0010-image-libraries.md) |
| IJG libjpeg | `9f` | `IJG` | [`scripts/build-image-libs.sh`](scripts/build-image-libs.sh), [ADR 0010](docs/decisions/0010-image-libraries.md) |
| PlutoVG | `1.3.3` | `MIT` | [`scripts/build-image-libs.sh`](scripts/build-image-libs.sh), [ADR 0010](docs/decisions/0010-image-libraries.md) |
| PlutoSVG | `0.0.8` | `MIT` | [`scripts/build-image-libs.sh`](scripts/build-image-libs.sh), [ADR 0010](docs/decisions/0010-image-libraries.md) |
| libffi | `3.8.2` | `MIT` | [`scripts/build-wayland.sh`](scripts/build-wayland.sh), [ADR 0013](docs/decisions/0013-client-protocol.md) |
| Wayland & wayland-protocols | `1.26.0` / `1.50` | `MIT` | [`scripts/build-wayland.sh`](scripts/build-wayland.sh), [ADR 0013](docs/decisions/0013-client-protocol.md) |
| `wlr-layer-shell-unstable-v1` XML | v4 (vendored) | `MIT` (Copyright © 2017 Drew DeVault) | [`protocols/wlr-layer-shell-unstable-v1.xml`](protocols/wlr-layer-shell-unstable-v1.xml) |
| libxkbcommon | `1.13.2` | `MIT` | [`scripts/build-havoc.sh`](scripts/build-havoc.sh), [ADR 0015](docs/decisions/0015-third-party-wayland-client.md) |
| libdrm | `2.4.125` | `MIT` | [`scripts/build-mesa.sh`](scripts/build-mesa.sh), [ADR 0016](docs/decisions/0016-mesa-gpu-build.md) |
| Mesa (GBM / EGL / GLES2 / Gallium) | `25.0.0` | `MIT` (and component permissive licenses) | [`scripts/build-mesa.sh`](scripts/build-mesa.sh), [ADR 0016](docs/decisions/0016-mesa-gpu-build.md) |

## Fonts and Runtime Data

| Component | Pinned Version | License | Source |
| :--- | :--- | :--- | :--- |
| Inter font family | `4.1` | `OFL-1.1` | [`scripts/build-text-deps.sh`](scripts/build-text-deps.sh) (`/usr/share/fonts/Inter-OFL.txt`) |
| Cascadia Mono font | `3dd78844021e` | `OFL-1.1` | [`scripts/build-text-deps.sh`](scripts/build-text-deps.sh) (`/usr/share/fonts/CascadiaMono-OFL.txt`) |
| Time zone data (`tzdata`) | host package | Public Domain | [`scripts/install-zoneinfo.sh`](scripts/install-zoneinfo.sh) |
| CA certificates (`ca-certificates`) | host package | Mozilla / Debian bundle | [`scripts/build-initramfs.sh`](scripts/build-initramfs.sh), [`scripts/build-disk.sh`](scripts/build-disk.sh) |

## Build-Time-Only Tools

These tools are downloaded only on the build host to cross-compile Mesa and are not included in BrisaOS runtime images:

| Component | Pinned Version | License | Build Script |
| :--- | :--- | :--- | :--- |
| Zig | `0.14.1` | `MIT` | [`scripts/build-mesa.sh`](scripts/build-mesa.sh) |
| MarkupSafe | `3.0.2` | `BSD-3-Clause` | [`scripts/build-mesa.sh`](scripts/build-mesa.sh) |
| Mako | `1.3.10` | `MIT` | [`scripts/build-mesa.sh`](scripts/build-mesa.sh) |

## Original Assets and Trademarks

All icons, the BrisaOS logo (`share/icons/`), and wallpapers (`share/wallpapers/`) are original works created for BrisaOS under the MIT License. BrisaOS does not ship any Microsoft-owned fonts, icons, artwork, or binaries, and is an independent project not affiliated with Microsoft or Windows.
