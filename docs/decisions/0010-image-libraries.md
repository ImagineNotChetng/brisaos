# 0010: Image loading libraries (PNG, JPEG, SVG)

- **Status:** Accepted
- **Date:** 2026-11-27
- **Roadmap task:** 7.7

## Context

WinLinux needs to load raster images (PNG and JPEG for wallpapers, avatars, thumbnails, and the Phase 11 image viewer) and vector graphics (SVG for resolution-independent Fluent-style UI icons) into `gfx::Canvas` `ARGB8888` surfaces.

Constraints:

- Static `musl` binaries compiled with `musl-gcc` and minimal C++17 (`-std=c++17 -fno-exceptions -fno-rtti -nostdinc++`).
- Pinned, SHA-256-verified source tarballs cached in CI, matching mbedTLS ([0008](0008-tls-library.md)) and FreeType/HarfBuzz ([0009](0009-font-rendering.md)).
- Security: Phase 11 includes a general-purpose Image Viewer (`11.6`) and Phase 13 requires a security review of all untrusted file parsers (`13.7`), so PNG and JPEG decoders should be battle-tested against malformed files.
- Minimal host build tooling: avoid pulling in heavy build systems (`cmake`, `rustc`, GLib/Cairo) if pure-C libraries compile cleanly with `musl-gcc` and existing tools.

## Options considered

1. **`zlib` + `libpng` + `libjpeg` (IJG) + `plutosvg`/`plutovg` (pure C, MIT/BSD/zlib/PNG licenses).**
   *Pros:* industry-standard, OSS-Fuzz-hardened PNG and JPEG decoders; `plutosvg` + `plutovg` is pure C (no C++ STL required under `-nostdinc++`), handles SVG 1.1 geometric paths, strokes, opacity, transforms, gradients, `<defs>`/`<use>`, `<clipPath>`, and `viewBox`; every library builds cleanly with `musl-gcc` without `cmake` or `meson`.
   *Cons:* five upstream tarballs to pin and cache (about 4.5 MB total download); IJG `libjpeg` is slightly slower than SIMD-accelerated `libjpeg-turbo` (acceptable for UI wallpapers and viewer).
2. **`zlib` + `libpng` + `libjpeg` (IJG) + `NanoSVG`.**
   *Pros:* smallest SVG decoder (~30 KB, two C headers).
   *Cons:* `NanoSVG` omits `<clipPath>`, `<mask>`, and several SVG icon features common in real-world icon packs.
3. **`stb_image` + `NanoSVG`.**
   *Pros:* single-header libraries, smallest footprint (~100 KB total), zero build scripts.
   *Cons:* `stb_image` is less hardened against adversarial/corrupt PNG and JPEG files (weak fit for `11.6` and `13.7`) and `NanoSVG` has a smaller SVG feature set.
4. **`zlib` + `libpng` + `libjpeg-turbo` + `plutosvg`/`plutovg`.**
   *Pros:* SIMD-accelerated JPEG decoding.
   *Cons:* `libjpeg-turbo` 3.x requires adding `cmake` (and optionally `nasm`) to both WSL and CI environments.
5. **`lunasvg` or `resvg` or `librsvg` for SVG.**
   *Cons:* `lunasvg` depends on the C++ STL (incompatible with `-nostdinc++`); `resvg` requires a Rust toolchain; `librsvg` pulls in Rust, Cairo, GLib, and Pango.

## Decision

Use **`zlib` + `libpng` + `libjpeg` (IJG) + `plutosvg`/`plutovg`** (option 1), all pinned, SHA-256-verified, and compiled statically with `musl-gcc` via `scripts/build-image-libs.sh` into `build/imagelibs/`.

## Consequences

- PNG, JPEG (baseline and progressive), and full geometric SVG icons decode safely into straight-alpha `ARGB8888` `gfx::Image` buffers ready for `gfx::Canvas`.
- Adds one pinned build script (`scripts/build-image-libs.sh`) and a matching CI cache entry, without adding any new host build tools (`cmake`, `meson`, `nasm`, or `rustc`).
- `zlib` is now available in `build/imagelibs/` for future subsystems (packaging, decompression) without duplicating it.
- If JPEG decoding throughput ever becomes measurable on high-resolution photos, `libjpeg-turbo` is API/ABI-compatible with IJG `libjpeg` and can be swapped in transparently in `scripts/build-image-libs.sh`.
