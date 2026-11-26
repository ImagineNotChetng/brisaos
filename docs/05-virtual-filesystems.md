# Virtual Kernel Filesystems (`/proc`, `/sys`, `/dev`)

This document explains why our `/init` program mounts `/proc`, `/sys`, and `/dev` at boot and how they expose live kernel and hardware information.

## Why Virtual Filesystems?

Unlike normal folders on a hard drive, `/proc`, `/sys`, and `/dev` do not store real files on disk. They are **virtual interfaces** created in memory by the Linux kernel so user-space programs can inspect system state and talk to hardware using standard file operations (`open`, `read`, `write`).

---

## The Three Essential Mounts

1. **`/proc` (`procfs`)**
   * Exposes running processes, CPU info (`/proc/cpuinfo`), uptime (`/proc/uptime`), and live RAM statistics (`/proc/meminfo`).
   * In [`init/init.c`](../init/init.c), `print_memory_summary()` reads the first three lines of `/proc/meminfo` (`MemTotal`, `MemFree`, `MemAvailable`) right after mounting to confirm `procfs` is working.

2. **`/sys` (`sysfs`)**
   * Exposes the kernel's device and driver tree (PCI devices, block disks, display adapters under `/sys/class/drm`, input devices, power state).

3. **`/dev` (`devtmpfs`)**
   * Exposes device nodes such as `/dev/console`, `/dev/tty0`, `/dev/dri/card0` (GPU), and `/dev/input/event*` (keyboard and mouse).
   * When booting directly into an `initramfs`, the kernel does not auto-mount `devtmpfs` onto `/dev`, so our `/init` mounts it explicitly. If the kernel (or an earlier stage) already mounted `/dev`, `mount()` returns `EBUSY`, which our `mount_fs()` helper also handles cleanly as a success.

---

## Additional Virtual Mounts and Standard Symlinks

After mounting `/proc`, `/sys`, and `/dev`, [`init/init.c`](../init/init.c) sets up:

* **`/dev/pts` (`devpts`)**: pseudo-terminal slave devices for interactive terminals (`mode=0620`).
* **`/dev/shm` (`tmpfs`)**: POSIX shared memory (`nosuid,nodev,mode=1777`).
* **`/tmp` (`tmpfs`)**: temporary files (`nosuid,nodev,mode=1777`).
* **`/run` (`tmpfs`)**: runtime state files and PID files (`nosuid,nodev,mode=0755`).
* **Standard descriptor symlinks**: `/dev/fd` → `/proc/self/fd`, `/dev/stdin` → `/proc/self/fd/0`, `/dev/stdout` → `/proc/self/fd/1`, and `/dev/stderr` → `/proc/self/fd/2`.
