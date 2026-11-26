# Root Filesystem Hierarchy

WinLinux follows the **Filesystem Hierarchy Standard (FHS) with a merged `/usr` layout**, as recorded in [ADR 0005](decisions/0005-filesystem-hierarchy.md).

## Directory Layout

| Path | Purpose | Mode |
| :--- | :--- | :--- |
| `/bin` | Essential user binaries (`/bin/sh`, core utilities) | `0755` |
| `/sbin` | System binaries (`init`, filesystem check, mount/swap tools) | `0755` |
| `/lib` | Shared libraries / kernel modules (future phases) | `0755` |
| `/usr` | Merged hierarchy containing symlinks to `/bin`, `/sbin`, `/lib` | `0755` |
| `/usr/bin` | Symlink `-> ../bin` | symlink |
| `/usr/sbin` | Symlink `-> ../sbin` | symlink |
| `/usr/lib` | Symlink `-> ../lib` | symlink |
| `/etc` | Host-specific configuration (`hostname`, `fstab`, `services.d/`) | `0755` |
| `/var` | Variable persistent data (`var/log/` for boot and kernel logs) | `0755` |
| `/home` | User home directories | `0755` |
| `/root` | Superuser home directory (`HOME=/root`) | `0700` |
| `/boot` | Kernel and EFI system partition mount point (`/boot/efi`) | `0755` |
| `/mnt` | Temporary manual mount point | `0755` |
| `/dev` | Kernel `devtmpfs` device nodes (`/dev/pts`, `/dev/shm`) | `0755` |
| `/proc` | Kernel `procfs` virtual filesystem | `0755` |
| `/sys` | Kernel `sysfs` virtual filesystem | `0755` |
| `/run` | Volatile runtime state (`tmpfs`, service PID files) | `0755` |
| `/tmp` | Volatile temporary files (`tmpfs`) | `1777` |

## Design Rationale

* **No binary duplication:** Because `/usr/bin`, `/usr/sbin`, and `/usr/lib` are relative symlinks to `/bin`, `/sbin`, and `/lib`, scripts referencing either `/bin/sh` or `/usr/bin/sh` resolve to the exact same static binary without extra disk or RAM usage.
* **Compatibility:** Standard FHS paths ensure compatibility with POSIX scripts, C libraries (`musl`), kernel expectations, and future Wayland/Linux/Wine applications.
* **Windows-inspired UX stays in the UI layer:** User-friendly names (such as "Users", "System", or virtual folder views) will be presented by the graphical File Explorer in Phase 11 rather than altering low-level root paths.

## Implementation

[`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh) creates this FHS tree in the initramfs staging directory so both the early RAM boot environment and future disk root filesystems share the same layout.
