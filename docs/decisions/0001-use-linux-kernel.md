# 0001: Use the official Linux kernel instead of writing our own

- **Status:** Accepted
- **Date:** 2026-11-24
- **Roadmap task:** 0.1

## Context

The project's goal is a lightweight desktop OS with a Windows 11-inspired user experience. That needs drivers for real hardware (GPUs, Wi-Fi, storage, USB, audio), a solid scheduler and memory manager, and security fixes over time. Writing and maintaining that from scratch would take most of the project's effort before any user-visible work could start.

## Options considered

1. **Write our own kernel**: full control and a great learning exercise, but years of work before it runs on common hardware, and every driver must be written by us.
2. **Use the official Linux kernel**: mature, supports most x86_64 hardware, actively maintained with LTS releases. We accept its design and its GPL-2.0 license for the kernel itself.
3. **Use another existing kernel (e.g. a BSD)**: mature too, but with less hardware coverage (especially GPUs and Wi-Fi) and no direct path to Wine's `NTSYNC` driver.

## Decision

Use the official Linux kernel (currently 6.18 LTS, pinned in `scripts/build-kernel.sh`) with our own configuration in `kernel/minimal.config`. Everything above the kernel (init, shell, graphics, desktop, apps) is built by this project.

## Consequences

- Hardware support, scheduling, memory management and filesystems come from Linux; our work focuses on user space.
- We depend on Linux interfaces (`/proc`, `/sys`, DRM/KMS, evdev, netlink) and must follow their changes when upgrading kernels.
- Kernel upgrades are deliberate: change the pinned version and checksum, rebuild, and pass `make test`.
- Existing Linux software (Mesa, Wine, browsers) can run on the system later, which shapes decisions such as the window system protocol (roadmap 8.1).
