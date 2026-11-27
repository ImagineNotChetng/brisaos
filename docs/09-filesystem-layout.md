# Root Filesystem Hierarchy

WinLinux follows the **Filesystem Hierarchy Standard (FHS) with a merged `/usr` layout**, as recorded in [ADR 0005](decisions/0005-filesystem-hierarchy.md).

## Directory Layout

| Path | Purpose | Mode |
| :--- | :--- | :--- |
| `/bin` | Essential user binaries (`/bin/sh`, core utilities) | `0755` |
| `/sbin` | System binaries (`init`, filesystem check, mount/swap tools) | `0755` |
| `/lib` | Kernel modules (`/lib/modules/<release>/`), shared libraries in future phases | `0755` |
| `/usr` | Merged hierarchy containing symlinks to `/bin`, `/sbin`, `/lib` | `0755` |
| `/usr/bin` | Symlink `-> ../bin` | symlink |
| `/usr/sbin` | Symlink `-> ../sbin` | symlink |
| `/usr/lib` | Symlink `-> ../lib` | symlink |
| `/usr/share/fonts` | Default UI (`Inter-Regular.ttf`, `Inter-SemiBold.ttf`) and monospace (`CascadiaMono.ttf`) fonts plus OFL licenses ([`docs/12`](12-graphics.md#text-rendering-76)) | `0755` |
| `/usr/share/keymaps` | Console keyboard layouts (`us`, `es`, `latam`); `/etc/keymap` names the default ([`docs/10`](10-devices.md#keyboard-layouts-text-console)) | `0755` |
| `/usr/share/zoneinfo` | Time zone files; `/etc/localtime` links to one of them ([`docs/10`](10-devices.md#time-and-time-zones)) | `0755` |
| `/etc` | Host-specific configuration (`hostname`, `fstab`, `services.d/`) | `0755` |
| `/var` | Variable persistent data (`var/log/` for boot and kernel logs) | `0755` |
| `/home` | User home directories | `0755` |
| `/root` | Superuser home directory (`HOME=/root`) | `0700` |
| `/boot` | Kernel and EFI system partition mount point (`/boot/efi`) | `0755` |
| `/media` | Removable drives automounted by `devd` (`/media/<LABEL>`, [`docs/10`](10-devices.md#usb-storage-automount)) | `0755` |
| `/mnt` | Temporary manual mount point | `0755` |
| `/dev` | Kernel `devtmpfs` device nodes (`/dev/pts`, `/dev/shm`), plus `/dev/disk/by-label`, `/dev/disk/by-uuid` and rule symlinks managed by `devd` ([`docs/10`](10-devices.md)) | `0755` |
| `/proc` | Kernel `procfs` virtual filesystem | `0755` |
| `/sys` | Kernel `sysfs` virtual filesystem | `0755` |
| `/run` | Volatile runtime state (`tmpfs`, service PID files, `/run/user/0` as `XDG_RUNTIME_DIR` `0700` for Wayland sockets) | `0755` |
| `/tmp` | Volatile temporary files (`tmpfs`) | `1777` |

## Design Rationale

* **No binary duplication:** Because `/usr/bin`, `/usr/sbin`, and `/usr/lib` are relative symlinks to `/bin`, `/sbin`, and `/lib`, scripts referencing either `/bin/sh` or `/usr/bin/sh` resolve to the exact same static binary without extra disk or RAM usage.
* **Compatibility:** Standard FHS paths ensure compatibility with POSIX scripts, C libraries (`musl`), kernel expectations, and future Wayland/Linux/Wine applications.
* **Windows-inspired UX stays in the UI layer:** User-friendly names (such as "Users", "System", or virtual folder views) will be presented by the graphical File Explorer in Phase 11 rather than altering low-level root paths.

## Implementation

[`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh) creates this FHS tree in the initramfs staging directory so both the early RAM boot environment and disk root filesystems share the same layout.

## Disk Image Layout (`make disk`)

[`scripts/build-disk.sh`](../scripts/build-disk.sh) populates `rootfs/` using the layout above (including `/sbin/init`, `/init -> sbin/init`, `/bin/sh`, core utilities, `/etc/`, and `/boot/bzImage` when built) and packages a 128 MiB GPT disk image at `build/winlinux.img` without requiring `sudo` or loop mounts:

| Partition | Sectors (`512` B) | Size | GPT Type / Format | Label / UUID |
| :--- | :--- | :--- | :--- | :--- |
| `p1` | `2048..67583` | `32 MiB` | EFI System Partition (`FAT32`) | `WINLINUXEFI` |
| `p2` | `67584..260095` | `94 MiB` | Linux filesystem (`ext4`) | `winlinux-root` (`49a8d8e6-7c3b-4d21-9b1f-100000000001`) |

## Booting from Disk (`switch_root`)

When booted with `root=LABEL=...`, `root=UUID=...`, or `root=/dev/...` on the kernel command line (for example via `make run-disk` or `make run-disk-serial`), the early `initramfs` stage in [`init/init.c`](../init/init.c) and [`init/rootdev.c`](../init/rootdev.c):

1. Mounts `/proc`, `/sys`, and `/dev` in the `initramfs`.
2. Reads `root=` from `/proc/cmdline` and scans `/sys/class/block` ext4 superblocks to locate the matching partition.
3. Runs `/sbin/e2fsck -p <dev>` (static `e2fsck`) before mounting. Exit codes `0` (clean) or `1`/`2` (repaired) mount read-write (unless `ro` is set on the kernel command line); any error (`>= 4`) or signal failure logs `[ERR]` and falls back to mounting `/` read-only (`MS_RDONLY`).
4. Mounts the ext4 root partition at `/newroot`, unmounts `/proc` and `/sys`, moves `/dev` into `/newroot/dev`, frees `initramfs` files, `chroot`s into `/newroot`, and `execv()`s `/sbin/init`.
5. On shutdown (`poweroff` / `reboot`), `init` unmounts virtual filesystems and remounts `/` read-only (`MS_REMOUNT | MS_RDONLY`) before calling `reboot()`.

## `/etc/fstab` Mounts

[`etc/fstab`](../etc/fstab) defines additional filesystems mounted by [`init/fstab.c`](../init/fstab.c) during boot (`devpts` on `/dev/pts`, `tmpfs` on `/dev/shm`, `/tmp`, `/run`, `/var/tmp`, and `/dev/vda1` on `/boot/efi` with `nofail` so RAM-only boots skip the missing disk ESP cleanly). Standard mount options (`ro`, `rw`, `nosuid`, `nodev`, `noexec`, `relatime`, `sync`, `nofail`, `defaults`) and filesystem-specific options (`mode=...`) are supported.

## Verification

* `make disk` builds `build/winlinux.img` from `rootfs/`.
* `make run-disk` / `make run-disk-serial` boot `build/winlinux.img` in QEMU (`root=LABEL=winlinux-root rw`).
* `make test` runs [`scripts/test-disk-boot.sh`](../scripts/test-disk-boot.sh) (booting a copy of `build/winlinux.img` twice to verify `e2fsck`, ext4 `/`, `/etc/fstab` mounts, `/var/log` accumulation, `/dev/zram0` swap, and file persistence across `poweroff`) and [`scripts/test-fsck-ro.sh`](../scripts/test-fsck-ro.sh) (verifying read-only fallback on `e2fsck` errors).




