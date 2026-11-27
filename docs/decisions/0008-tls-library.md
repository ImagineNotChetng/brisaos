# 0008: TLS library for HTTPS

- **Status:** Accepted
- **Date:** 2026-11-27
- **Roadmap task:** 6.5

## Context

WinLinux needs HTTPS support in `fetch` and later in the system updater (`14.4`) and desktop/apps. Writing a TLS stack from scratch is unsafe and out of scope, so we must choose an external TLS library that links cleanly into static `musl` C/C++ binaries while respecting the project's minimal RAM/disk footprint and licensing goals. Note that Ubuntu's `lib*-dev` static archives are compiled against glibc, so whichever library is chosen must be built from a pinned, SHA-256-verified source tarball with `musl-gcc` (cached in CI alongside the kernel).

## Options considered

1. **mbedTLS (`3.6` LTS, Apache-2.0)**: widely used, modular C library supporting TLS 1.2 and TLS 1.3, small static client footprint (~200–350 KB), clean CMake/Make build with `musl-gcc`, actively maintained LTS branch. Downside: adds a new third-party C library build dependency (plus CA root certificates from `ca-certificates` to verify servers).
2. **BearSSL (`0.6`, MIT)**: ultra-small static footprint (~60–100 KB), zero dynamic allocation, simple Makefile. Downside: TLS 1.2 only (no TLS 1.3) and upstream development has effectively stalled.
3. **OpenSSL / LibreSSL (Apache-2.0 / ISC)**: full TLS 1.3 and broad third-party ecosystem compatibility, but significantly larger static binaries (~2–4 MB per static binary) and heavier build time.

## Decision

Use **mbedTLS (3.6 LTS)** built statically with `musl-gcc` from a pinned, SHA-256-verified source archive, paired with the system CA bundle (`/etc/ssl/certs/ca-certificates.crt`) for certificate verification.

## Consequences

- `fetch` (`6.4`) and future HTTPS clients (including the Phase 14 updater) can perform verified TLS 1.2/1.3 connections with a modest static binary footprint.
- Adds `mbedTLS` (pinned tarball + SHA-256 checksum, compiled with `musl-gcc` and cached in CI) and `ca-certificates` (for root CAs in the rootfs) as build dependencies.
- Later C++ / third-party components that expect OpenSSL APIs would either wrap mbedTLS or revisit TLS linkage when dynamic linking is evaluated.
