# 0003: C library for static user-space binaries

- **Status:** Accepted
- **Date:** 2026-11-26
- **Roadmap task:** 3.1

## Context

Phase 3 introduces external programs and core utilities (`3.4`, `3.11`, `3.12`) packaged inside the initramfs (and later the root filesystem). Currently `build/init` (~999 KB) and `build/sh` (~964 KB) are statically linked against glibc via `gcc -static`. Static glibc produces nearly 1 MB per binary and has well-known NSS limitations (`getaddrinfo` / user lookups) when statically linked. WinLinux targets minimal RAM/CPU use and zero bloat.

## Options considered

1. **Switch to `musl` (`musl-gcc -static`)**: small static C binaries (tens of KB instead of ~1 MB each), MIT-licensed, designed for clean static linking including DNS resolution later in Phase 6. Requires installing the `musl-tools` package (`musl-gcc`) in the build environment and CI.
2. **Keep glibc static (`gcc -static`)**: zero new build dependencies, full glibc compatibility, but adds ~1 MB per static binary (which grows quickly across 25+ utilities unless everything is a single multicall binary) and complicates static DNS/NSS in later phases.

## Decision

Switch C compilation of user-space binaries (`init`, `sh`, core utilities) to `musl-gcc -static`.

## Consequences

- `musl-tools` is added as a build dependency in local setup instructions and `.github/workflows/ci.yml`.
- Static binary and `initramfs.cpio.gz` sizes drop significantly.
- `make check` can continue running `gcc -fanalyzer` on the C sources while target binaries compile with `musl-gcc -static` (with any musl header portability issues caught at build time).
- When C++ components arrive in Phase 7+, we will evaluate whether to pair them with a musl C++ toolchain or revisit dynamic linking.
