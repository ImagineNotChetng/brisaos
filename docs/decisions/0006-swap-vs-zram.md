# 0006: Memory overcommit strategy (Swap vs zram)

- **Status:** Accepted
- **Date:** 2026-11-26
- **Roadmap task:** 4.7

## Context

WinLinux boots in QEMU with 512 MB RAM and targets low memory usage without unnecessary disk I/O or bloat. Phase 4 task `4.7` asks us to decide between disk-backed swap (a swap partition or `/swapfile`) and compressed in-memory swap (`zram`). Currently `kernel/minimal.config` has `CONFIG_SWAP=y` and `# CONFIG_ZRAM is not set`.

## Options considered

1. **`zram` compressed RAM swap (`CONFIG_ZRAM=y`)**: creates `/dev/zram0` as a compressed block device in RAM and activates it with `swapon`. Zero extra disk partition or swapfile overhead, faster than virtual disk I/O, avoids flash/disk wear, and fits WinLinux's minimal-RAM goal. Requires enabling `CONFIG_ZRAM` (and a compression backend such as `LZ4` or `LZO`) in `kernel/minimal.config` and rebuilding `build/bzImage`, plus implementing `mkswap` / `swapon` support (or a small `zram` setup utility/service).
2. **Disk-backed swap partition or `/swapfile`**: uses existing `CONFIG_SWAP=y` without rebuilding the kernel, but adds disk space overhead, slower I/O, and partitioning complexity.

## Decision

Adopt **Option 1 — `zram` compressed RAM swap** (`/dev/zram0` with `lz4` compression), configured at boot by `init` using `swapon()`.

## Consequences

- `kernel/minimal.config` must enable `CONFIG_ZRAM=y` (and compression backend) and `build/bzImage` must be rebuilt (`make kernel`).
- Minimal `mkswap` and `swapon`/`swapoff` utilities (or `swapon()` setup) are added in `src/utils/` and verified via `/proc/swaps` in `make test`.
- Disk images remain simple (EFI System Partition + ext4 root partition) with no dedicated swap partition required.
