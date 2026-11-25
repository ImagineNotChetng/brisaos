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

We started from Linux's `x86_64` `defconfig` (which already includes VirtIO drivers for QEMU, `DEVTMPFS`, `INPUT_EVDEV`, `DRM_VIRTIO_GPU`, `EXT4_FS`, and `KVM_GUEST`) and explicitly enabled five additional features:

1. **`CONFIG_FB` & `CONFIG_DRM_FBDEV_EMULATION`**
   Provides framebuffer emulation over DRM so graphical output works cleanly from early boot in QEMU.
2. **`CONFIG_FRAMEBUFFER_CONSOLE`**
   Allows the kernel to render early boot messages and text consoles directly on the graphical display instead of only a serial port.
3. **`CONFIG_DRM_BOCHS`**
   Adds support for QEMU's standard Bochs/VGA display device in addition to `virtio-gpu`.
4. **`CONFIG_NTSYNC`**
   Enables the Linux kernel's NT synchronization primitive driver, which improves performance and compatibility for future Windows applications running via Wine.

---

## How It Is Built

Because compiling tens of thousands of kernel source files across the Windows/WSL boundary (`/mnt/d/`) is slow, the kernel source tree is built inside WSL's native Linux filesystem (`~/os-kernel/linux-6.18.65`) using all CPU cores:

```bash
cd ~/os-kernel/linux-6.18.65
./scripts/config --enable FB --enable DRM_FBDEV_EMULATION --enable FRAMEBUFFER_CONSOLE --enable DRM_BOCHS --enable NTSYNC
make olddefconfig
cp .config /mnt/d/Proyectos/os/kernel/minimal.config
make -j$(nproc)
cp arch/x86/boot/bzImage /mnt/d/Proyectos/os/build/bzImage
```

*(In the future, we can trim unused drivers from `minimal.config` to shrink `bzImage` further and speed up boot time even more.)*
