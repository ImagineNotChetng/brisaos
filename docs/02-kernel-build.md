# Linux Kernel Configuration and Build

This document explains how the Linux kernel for our operating system is configured, compiled, and prepared for booting in QEMU.

## Kernel Version & Architecture

* **Kernel:** Linux `6.18.65` (Long-Term Support / LTS)
* **Target Architecture:** `x86_64`
* **Output Artifact:** `build/bzImage` (ignored by Git)
* **Saved Configuration:** [`kernel/minimal.config`](../kernel/minimal.config)

---

## What is `bzImage`?

`bzImage` (*Big zImage*) is the standard compressed, bootable Linux kernel binary for `x86_64` PCs. When QEMU (or a real PC bootloader) powers on, it loads `bzImage` into memory, decompresses the kernel, initializes hardware drivers, and then hands control over to our first user-space program (`/init`).

---

## Configuration Choices

We started from Linux's `x86_64` `defconfig` (which already includes VirtIO drivers for QEMU, `DEVTMPFS`, `INPUT_EVDEV`, `DRM_VIRTIO_GPU`, `EXT4_FS`, and `KVM_GUEST`) and explicitly changed the following:

1. **`CONFIG_FB` & `CONFIG_DRM_FBDEV_EMULATION`**
   Provides framebuffer emulation over DRM so graphical output works cleanly from early boot in QEMU.
2. **`CONFIG_FRAMEBUFFER_CONSOLE`**
   Allows the kernel to render early boot messages and text consoles directly on the graphical display instead of only a serial port.
3. **`CONFIG_DRM_BOCHS`**
   Adds support for QEMU's standard Bochs/VGA display device in addition to `virtio-gpu`.
4. **`CONFIG_NTSYNC`**
   Enables the Linux kernel's NT synchronization primitive driver, which improves performance and compatibility for future Windows applications running via Wine.
5. **`CONFIG_ZRAM`, `CONFIG_ZRAM_BACKEND_LZ4`, `CONFIG_ZRAM_DEF_COMP_LZ4`**
   Enables compressed in-memory block devices (`/dev/zram0`) with `lz4` compression for zero-disk-overhead swap ([ADR 0006](decisions/0006-swap-vs-zram.md)).

6. **Loadable modules** (`CONFIG_MODULES`, `CONFIG_MODULE_COMPRESS_XZ`, `CONFIG_MODULE_DECOMPRESS`)
   Drivers for optional or hot-pluggable hardware (USB storage, physical Ethernet NICs, `i915`, sound, the Wi-Fi stack) are built as XZ-compressed modules and loaded on demand by `devd`/`modprobe`. See [`docs/10`](10-devices.md#kernel-modules) for the list and the reasoning.

7. **nftables firewall (`CONFIG_NF_TABLES`, `CONFIG_NF_TABLES_INET`, `CONFIG_NFT_CT`, `CONFIG_NFT_REJECT`, `CONFIG_NFT_REJECT_INET`)**
   Enables the `nf_tables` `inet` packet filter and connection tracking expression used by `/sbin/fwctl` ([`docs/11`](11-networking.md#default-firewall-fwctl-and-nf_tables)).

---

## How It Is Built

Run `make kernel` (or [`scripts/build-kernel.sh`](../scripts/build-kernel.sh)) inside Linux/WSL. It needs the usual kernel build tools (on Ubuntu: `build-essential flex bison bc libelf-dev libssl-dev`) and takes a few minutes. The script:

1. **Downloads** the pinned release (`KERNEL_VERSION` in the script) from `cdn.kernel.org`, unless it is already cached.
2. **Verifies** the tarball against the pinned SHA-256 checksum (`KERNEL_SHA256`, copied from kernel.org's `sha256sums.asc`). On a mismatch it deletes the file and stops.
3. **Extracts** the source (into a temporary directory first, so an interrupted run never leaves a half-extracted tree).
4. **Builds** with our saved configuration: copies `kernel/minimal.config` to `.config`, runs `make olddefconfig` and `make -j$(nproc) bzImage modules`. `KBUILD_BUILD_USER`/`KBUILD_BUILD_HOST` are set to `winlinux` so the kernel banner does not contain the build machine's user and host names.
5. **Copies** `arch/x86/boot/bzImage` to `build/bzImage` and runs `make modules_install INSTALL_MOD_STRIP=1` into a staging directory, moving the result to `build/modules/<release>/` (without the `build`/`source` symlinks). `modules_install` calls the host's `depmod` (package `kmod`) to write `modules.dep` and `modules.alias`.

Trees and tarballs of other kernel versions in the work directory are deleted at the start, so after a version upgrade only the current one is kept.

### In CI

[`.github/workflows/ci.yml`](../.github/workflows/ci.yml) caches the kernel at two levels, both keyed by the hash of `kernel/minimal.config` and `scripts/build-kernel.sh`:

1. **`build/bzImage` + `build/modules`**: when neither file changed, the kernel is restored and not built at all.
2. **The build tree** (`~/.cache/winlinux-kernel`: tarball, source and object files, about 2.5 GB before compression): when they changed, the newest previous tree is restored (`restore-keys`) and `make kernel` runs incrementally. Kbuild records which `CONFIG_` options each object depends on, so only the affected files are recompiled; the new tree is then saved under the new key.

Measured locally with 4 jobs (like the CI runner): a full build takes about 20 minutes, a restored tree with a small change (a couple of drivers) about 20 seconds, and a broad change (re-enabling `FTRACE`/`KPROBES`, used throughout the kernel) about 6.5 minutes. To force a full rebuild in CI, change the `v2` prefix of the `bzImage-modules` key and delete the `kernel-tree-*` caches in the repository's Actions settings.

Because compiling tens of thousands of kernel source files across the Windows/WSL boundary (`/mnt/d/`) is slow, the source tree lives in WSL's native Linux filesystem: `~/.cache/winlinux-kernel/` by default, or the directory in the `KERNEL_WORK_DIR` environment variable. Running it again reuses the download and only recompiles what changed.

### Changing the configuration

To enable or disable a kernel option, edit the configuration in the work tree and save it back to the repository, then rebuild:

```bash
cd ~/.cache/winlinux-kernel/linux-6.18.65
./scripts/config --enable SOME_OPTION      # or: make menuconfig
make olddefconfig
cp .config /mnt/d/Proyectos/os/kernel/minimal.config
cd /mnt/d/Proyectos/os && make kernel && make test
```

The options in [Configuration Choices](#configuration-choices) were originally enabled this way, on top of `defconfig`:
`./scripts/config --enable FB --enable DRM_FBDEV_EMULATION --enable FRAMEBUFFER_CONSOLE --enable DRM_BOCHS --enable NTSYNC`.

### Upgrading the kernel version

Change `KERNEL_VERSION` and `KERNEL_SHA256` in `scripts/build-kernel.sh` (take the checksum from `https://cdn.kernel.org/pub/linux/kernel/v6.x/sha256sums.asc`), run `make kernel`, save the updated `.config` as above, and make sure `make test` passes.

---

## Trimmed Options (roadmap 5.7)

On top of moving optional drivers to modules (option 6 above), these were **disabled** because nothing on a modern x86_64 desktop or in QEMU uses them (`olddefconfig` then dropped the options that depended on them):

| Removed | Why |
| :--- | :--- |
| `NFS_FS`, `ROOT_NFS` (with `SUNRPC`, `LOCKD`) | Network filesystems / network root; WinLinux boots from a local disk |
| `NET_9P` (with `9P_FS`) | QEMU host folder sharing; not used |
| `PCCARD` (PCMCIA, CardBus, Yenta) | Laptop card slots obsolete since ~2010 |
| `AGP` (with `AGP_INTEL`, `AGP_AMD64`) | Pre-PCIe graphics bus (`INTEL_GTT`, needed by `i915`, became a module with it) |
| `PATA_AMD`, `PATA_OLDPIIX`, `PATA_SCH` | Legacy parallel-IDE controllers (`ATA_PIIX`, used by QEMU's IDE/CD-ROM, and AHCI stay) |
| `MACINTOSH_DRIVERS`, `EEEPC_LAPTOP`, `HW_RANDOM_VIA` | Hardware-specific drivers for Apple, Asus Eee PC and VIA CPUs |
| `FTRACE`, `KPROBES`, `BLK_DEV_IO_TRACE`, `SCHEDSTATS`, `DEBUG_STACK_USAGE`, `ACPI_DEBUG` | Kernel tracing and debugging aids with run-time cost; `DEBUG_STACK_USAGE` also printed "used greatest stack depth" lines on the console |

Deliberately **kept** although unused today: SELinux/audit (security model, Phase 13), device-mapper (disk encryption/LVM), `ISO9660_FS` (installer ISO, Phase 14), and the input menus for joysticks, tablets and touchscreens. (`NETFILTER` / `NF_TABLES` is now used by the Phase 6 firewall.)

## Size and Boot Time

Measured with [`scripts/measure-boot.sh`](../scripts/measure-boot.sh) (`bash scripts/measure-boot.sh [runs]`): average of 5 headless initramfs boots in QEMU with KVM (512 MiB, serial console) on the development machine (WSL2). *Kernel* is the kernel's own timestamp of `Run /init as init process`; *prompt* is wall-clock time from starting QEMU to the first `winlinux> ` prompt (includes QEMU start-up, firmware, kernel, `init`, `devd` coldplug and module loading).

| Configuration | `bzImage` (bytes) | Modules (bytes) | `initramfs.cpio.gz` (bytes) | Kernel → `/init` | QEMU start → prompt |
| :--- | ---: | ---: | ---: | ---: | ---: |
| `v0.5` (before Phase 5, all drivers built in) | 14,566,400 | — | 1,758,823 | 1.571 s | 3.259 s |
| After 5.2 (optional drivers as XZ modules) | 11,420,672 | 3,557,391 | 4,973,578 | 1.154 s | 2.736 s |
| After 5.7 (unused options removed) | **9,491,456** | 3,267,442 | 4,711,166 | **1.037 s** | **2.461 s** |

Overall `bzImage` shrank by 35% and the kernel reaches `/init` 34% sooner. The initramfs grew because it now carries the modules, `devd`, keymaps and time zones; only the modules a machine needs are ever loaded into kernel memory.
