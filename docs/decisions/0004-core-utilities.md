# 0004: Core utilities strategy

- **Status:** Accepted
- **Date:** 2026-11-26
- **Roadmap task:** 3.2

## Context

Phase 3 (`3.11` and `3.12`) requires a standard set of 27+ core utilities (`ls`, `cat`, `echo`, `mkdir`, `rmdir`, `rm`, `cp`, `mv`, `touch`, `ln`, `chmod`, `head`, `tail`, `grep`, `wc`, `ps`, `kill`, `free`, `df`, `du`, `mount`, `umount`, `dmesg`, `uname`, `date`, `sleep`, `clear`, plus `uptime`) so scripts and interactive shell sessions work as expected.

## Options considered

1. **Write our own minimal C utilities (with multicall or standalone binaries in `src/utils/`)**: fits WinLinux's goal of a fully custom, zero-bloat user space, avoids GPLv2 user-space dependencies, keeps every binary small (especially with `musl`) and covered by `make check` (`-fanalyzer`) and our own tests. Downside: more C code to write and maintain, and only essential POSIX flags are implemented initially.
2. **Ship `busybox-static` (or `toybox`) as a temporary base and replace parts over time**: provides immediate, battle-tested POSIX/Linux flag coverage for all utilities (`busybox-static` is packaged in Ubuntu). Downside: adds an external prebuilt binary dependency (GPLv2 for BusyBox) and defers writing our own user-space utilities.

## Decision

Write our own minimal C utilities as standalone programs in `src/utils/`, compiled statically with `musl-gcc`.

## Consequences

- `src/utils/` will house small, single-purpose C implementations built statically into `/bin/` in the initramfs and covered by `make check` (`-fanalyzer`) and unit/boot tests.
- Built-in `mem` and `uptime` will move out of `shell.c` into standalone `free` and `uptime` programs (`3.12`).
- Only essential POSIX/Linux flags are implemented initially; additional flags can be added incrementally as scripts and later phases need them.
