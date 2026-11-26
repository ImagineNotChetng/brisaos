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

---

## How It Is Built

Run `make kernel` (or [`scripts/build-kernel.sh`](../scripts/build-kernel.sh)) inside Linux/WSL. It needs the usual kernel build tools (on Ubuntu: `build-essential flex bison bc libelf-dev libssl-dev`) and takes a few minutes. The script:

1. **Downloads** the pinned release (`KERNEL_VERSION` in the script) from `cdn.kernel.org`, unless it is already cached.
2. **Verifies** the tarball against the pinned SHA-256 checksum (`KERNEL_SHA256`, copied from kernel.org's `sha256sums.asc`). On a mismatch it deletes the file and stops.
3. **Extracts** the source (into a temporary directory first, so an interrupted run never leaves a half-extracted tree).
4. **Builds** with our saved configuration: copies `kernel/minimal.config` to `.config`, runs `make olddefconfig` and `make -j$(nproc) bzImage modules`. `KBUILD_BUILD_USER`/`KBUILD_BUILD_HOST` are set to `winlinux` so the kernel banner does not contain the build machine's user and host names.
5. **Copies** `arch/x86/boot/bzImage` to `build/bzImage` and runs `make modules_install INSTALL_MOD_STRIP=1` into a staging directory, moving the result to `build/modules/<release>/` (without the `build`/`source` symlinks). `modules_install` calls the host's `depmod` (package `kmod`) to write `modules.dep` and `modules.alias`. CI caches `build/bzImage` and `build/modules` together.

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

*(In the future, we can trim unused drivers from `minimal.config` to shrink `bzImage` further and speed up boot time even more.)*
