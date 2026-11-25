# Initial RAM Filesystem (`initramfs`) and QEMU Booting

This document explains how our compiled `/init` binary is packaged alongside the Linux kernel and booted inside QEMU.

## What is `initramfs`?

Before an operating system mounts a real hard drive or SSD partition, the Linux kernel needs a tiny root filesystem in RAM so it can locate and run `/init`.

An **`initramfs`** (Initial RAM Filesystem) is a compressed `cpio` archive (`newc` format) loaded into memory by the bootloader (or directly by QEMU via `-initrd`). The kernel unpacks it into an in-memory filesystem (`tmpfs`/`rootfs`) and then executes `/init` as `PID 1`.

---

## Packaging Script ([`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh))

Our packaging script performs three steps:

1. **Compiles `init/init.c` statically** into `build/init`.
2. **Creates a clean staging directory** (`/tmp/winlinux-initramfs`) with:
   * `/init` (permissions `0755`, executable by the kernel)
   * `/dev` (required so the kernel's `CONFIG_DEVTMPFS_MOUNT=y` can automatically attach virtual device nodes such as `/dev/console` and `/dev/tty0` before `/init` runs)
   * `/proc` and `/sys` (mount points for upcoming kernel virtual filesystems)
3. **Archives and compresses** the directory tree into `build/initramfs.cpio.gz` using `cpio --format=newc` and `gzip`.

---

## Building with `make` ([`Makefile`](../Makefile))

The `Makefile` at the repository root wraps the scripts so the system builds and boots with one command (run inside Linux/WSL):

| Command | What it does |
| :--- | :--- |
| `make` | Runs `build-initramfs.sh` to produce `build/initramfs.cpio.gz`. It only rebuilds when `init/init.c`, `src/shell/shell.c` or the packaging script changed. |
| `make run` | Builds if needed, then boots QEMU with `run-qemu.sh`. |
| `make clean` | Deletes `build/init`, `build/sh` and `build/initramfs.cpio.gz`. It keeps `build/bzImage`, because the kernel is built outside the repository and takes long to rebuild. |

The scripts are invoked with `bash` explicitly, so they work even if their executable bit is lost (e.g. when the repository is edited from Windows).

---

## Booting in QEMU ([`scripts/run-qemu.sh`](../scripts/run-qemu.sh))

We test our operating system inside QEMU using hardware virtualization:

```bash
qemu-system-x86_64 \
    -enable-kvm \
    -m 512M \
    -kernel "$BUILD_DIR/bzImage" \
    -initrd "$BUILD_DIR/initramfs.cpio.gz" \
    -vga virtio \
    -append "console=tty0"
```

* **`-enable-kvm`**: Uses the host CPU's hardware virtualization (`/dev/kvm`) for near-native boot speed. The script only adds it when `/dev/kvm` is readable and writable by the current user; otherwise it prints a notice and QEMU falls back to software emulation (TCG), which works everywhere (e.g. CI runners without KVM) but boots much slower.
* **`-m 512M`**: Allocates 512 MB of virtual RAM to the guest OS.
* **`-kernel` / `-initrd`**: Loads our compiled Linux kernel and `initramfs` directly without needing a disk bootloader yet.
* **`-vga virtio`**: Attaches QEMU's VirtIO virtual GPU so our framebuffer console (and future graphical desktop) renders in the QEMU window.
* **`-append "console=tty0"`**: Directs kernel boot messages and `/init`'s standard output to the virtual graphical screen (`tty0`).

### Serial console mode (`make run-serial`)

`run-qemu.sh serial` (or `make run-serial`) boots without a window. It replaces `-vga virtio` with **`-nographic`** and the kernel command line with **`console=ttyS0`**:

* `-nographic` connects the guest's first serial port (`ttyS0`) to the terminal that launched QEMU (standard input and output).
* `console=ttyS0` makes the serial port the kernel console and therefore `/dev/console`, which is what `/init` and the shell read from and write to.

Kernel messages, the boot banner and the `winlinux>` prompt all appear in the terminal, and keystrokes go to the shell. This is what allows scripts and automated tests to drive the system without a screen. To quit QEMU from this mode, press `Ctrl+A` then `X` (or type `poweroff` in the shell).
