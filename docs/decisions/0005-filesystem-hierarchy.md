# 0005: Root filesystem hierarchy

- **Status:** Accepted
- **Date:** 2026-11-26
- **Roadmap task:** 4.1

## Context

Phase 4 moves WinLinux from a RAM-only `initramfs` onto a persistent GPT/ext4 disk image (`4.2`, `4.3`). Before creating the disk image layout, `/etc/fstab` (`4.5`), persistent logging in `/var/log` (`4.6`), and `switch_root`, we must decide the directory layout of the root filesystem. Constraints include compatibility with POSIX/Linux tools, future third-party Linux/Wayland/Wine applications (Phases 8, 11, and post-1.0), and keeping the root filesystem clean and minimal.

## Options considered

1. **Standard FHS with merged `/usr` (`/bin`, `/sbin`, `/lib`, `/etc`, `/var`, `/home`, `/boot`, `/root`, `/tmp`, `/run`, `/mnt`, `/proc`, `/sys`, `/dev`, with `/usr/bin -> /bin`, `/usr/sbin -> /sbin`, `/usr/lib -> /lib`)**: keeps standard Linux paths (`/bin/sh`, `/etc/services.d`, `/var/log`, `/home`) without duplicating binaries between `/` and `/usr`. Maximum compatibility with scripts, C libraries, kernel paths, and future third-party Linux/Wayland software. Windows-style presentation ("Users", "System", drive/folder labels) can be layered later in the File Explorer UI (Phase 11).
2. **Classic unmerged FHS**: separates `/bin` and `/usr/bin`, `/sbin` and `/usr/sbin`, `/lib` and `/usr/lib`. Standard, but introduces unnecessary directory duplication for a small, custom OS built from scratch.
3. **Custom Windows-like hierarchy (`/System`, `/Users`, `/ProgramData`, `/Temp`) with FHS compatibility symlinks (`/bin`, `/etc`, `/home`, `/var`)**: matches Windows naming at the filesystem root, but risks breaking tools that canonicalize paths (`realpath`), complicates packaging and scripts, and still exposes Unix paths in `/proc/mounts` and shells.

## Decision

Adopt **Option 1 — Standard FHS with merged `/usr`** (`/usr/bin -> ../bin`, `/usr/sbin -> ../sbin`, `/usr/lib -> ../lib`), preserving clean POSIX paths while keeping the root directory minimal.

## Consequences

- `scripts/build-initramfs.sh`, `make disk`, `/etc/fstab`, and `init` can rely on standard paths (`/bin`, `/sbin`, `/etc`, `/var/log`, `/home`, `/boot`).
- Any third-party tools or future Wayland/Wine software find standard FHS paths without fragile symlink workarounds.
- Windows 11-inspired user-facing names remain a UI concern for the desktop shell and File Explorer (Phase 10–11), documented in `docs/09-filesystem-layout.md`.
