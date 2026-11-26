# Operating System Architecture Overview

This document explains how our operating system is structured internally and how each layer works together from power-on to the graphical desktop.

## Core Philosophy

* **Kernel:** We use the official **Linux kernel** to handle low-level hardware communication, CPU scheduling, memory management, and device drivers.
* **User Space:** Everything above the kernel is built by us from the ground up, focusing on minimal RAM usage, zero background bloat, and a clean **Windows 11-inspired** user experience.
* **Languages:**
  * **C:** Used for system initialization (`init`), virtual filesystem setup, low-level kernel interfaces (`DRM/KMS`, `evdev`), and core utilities.
  * **C++:** Used for the window compositor, graphical UI framework, Windows 11 desktop components (Taskbar, Start Menu, File Explorer), and native applications.

---

## System Layers (Bottom to Top)

```text
+---------------------------------------------------------------+
|  5. Applications & Compatibility                              |
|     Native C++ apps, future Win32 (.exe) translation layer    |
+---------------------------------------------------------------+
|  4. Desktop Environment (Windows 11 Aesthetic)                |
|     Taskbar, Start Menu, File Explorer, Settings, Window UI   |
+---------------------------------------------------------------+
|  3. Graphics & Input Engine                                   |
|     Custom C++ Compositor, DRM/KMS (Display), evdev (Input)   |
+---------------------------------------------------------------+
|  2. Minimal User Space & Runtime                              |
|     Custom /init (PID 1), /proc /sys /dev mounts, Shell, libc |
+---------------------------------------------------------------+
|  1. Linux Kernel (bzImage)                                    |
|     CPU scheduler, RAM management, filesystem & GPU drivers   |
+---------------------------------------------------------------+
|  0. Hardware (or QEMU Virtual Machine)                        |
|     CPU (x86_64), RAM, VirtIO Disk/GPU/Network, Keyboard/Mouse|
+---------------------------------------------------------------+
```

---

## Boot Sequence Overview

1. **Power-On / QEMU:** Virtual hardware initializes and loads the Linux kernel (`bzImage`) along with an initial RAM disk (`initramfs`).
2. **Kernel Initialization:** Linux detects the CPU, memory, and virtual devices (keyboard, mouse, display, storage).
3. **First User Program (`PID 1`):** Once ready, the kernel executes `/init` inside the `initramfs`. If `/init` exits, the kernel panics and halts.
4. **System Setup:** Our `/init` mounts essential kernel interfaces (`/proc`, `/sys`, `/dev`) and launches the shell or graphical compositor.
5. **Devices:** The device manager `devd` replays and then follows kernel uevents to set up `/dev` ([`docs/10`](10-devices.md)).

---

## Repository Directory Structure

| Directory | Purpose |
| :--- | :--- |
| `docs/` | Technical documentation in English explaining every component we build. |
| `kernel/` | Kernel configuration files (`.config`) and notes on building the Linux kernel. |
| `init/` | Source code in C for our `init` program (`PID 1`) and early boot logic. |
| `rootfs/` | Staging directory for the root filesystem and `initramfs` contents. |
| `src/` | Source code for the shell, graphics engine, window manager, and desktop apps. |
| `scripts/` | Helper scripts to build the system, package images, and launch QEMU. |
| `build/` | Generated binaries (`bzImage`, `initramfs.cpio.gz`, disk images). Ignored by Git. |
