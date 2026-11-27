# 0009: Font rendering library and default UI font

- **Status:** Proposed
- **Date:** 2026-11-27
- **Roadmap task:** 7.5

## Context

Task 7.6 needs UTF-8 text drawn into the C++ canvas (`src/gfx/canvas.hpp`) with antialiasing, kerning, and line layout, and every later phase (compositor, shell, apps) depends on it. Two choices are needed:

1. **Rendering stack:** how font files become positioned, antialiased glyphs. Two separate jobs are involved: *rasterization* (outlines to coverage bitmaps) and *shaping* (UTF-8 text to glyph IDs and positions, including kerning, ligatures, and complex scripts).
2. **Default UI font:** it must be freely redistributable inside the image. Segoe UI, the Windows 11 font, is proprietary and cannot be shipped.

Constraints:

- Static `musl` binaries. Our C++ is built with `-std=c++17 -fno-exceptions -fno-rtti -nostdinc++`, so a C++ dependency must build under those flags.
- Like mbedTLS ([0008](0008-tls-library.md)), any library is built from a pinned, SHA-256-verified tarball with `musl-gcc` and cached in CI.
- Minimal RAM and disk use is a project goal.
- Kerning: modern fonts, including all candidates below, store kerning in the OpenType `GPOS` table, not in the legacy `kern` table. A renderer that reads only `kern` shows no kerning with these fonts.
- Phase 8.1 is likely to choose Wayland. Existing toolkits (GTK, Qt, Firefox) bring FreeType and HarfBuzz anyway, so the system would end up shipping them in either case.

## Options considered

### Rendering stack

1. **FreeType + HarfBuzz** (FreeType: FTL, BSD-style; HarfBuzz: MIT). The industry standard used by every Linux desktop, Android, and Chrome. FreeType rasterizes TrueType/CFF/variable fonts with good antialiasing and optional hinting. HarfBuzz handles full `GPOS` kerning, ligatures, and complex scripts (Arabic, Devanagari, ...), and its C++ is written for `-fno-exceptions -fno-rtti`. It ships a single-file amalgamation (`harfbuzz.cc`), so it can be compiled with one command, without meson.
   *Pros:* correct output for any script; well-tested against malformed fonts (fuzzed by OSS-Fuzz); the same libraries that Wayland apps will need.
   *Cons:* two new dependencies and the largest footprint. As a rough estimate, a trimmed FreeType is several hundred KB and HarfBuzz is about 1 MB+, or a few hundred KB with its `HB_LEAN`/`HB_TINY` build configs. The real cost must be measured with `scripts/measure-boot.sh`.
2. **FreeType only.** Rasterization and the legacy `kern` table only.
   *Pros:* one dependency.
   *Cons:* no `GPOS` kerning (so 7.6's "kerning" criterion fails with modern fonts), no ligatures or complex scripts. We would add HarfBuzz later anyway.
3. **HarfBuzz + own rasterizer.** HarfBuzz shapes and exposes glyph outlines (`hb_font_draw_glyph`). A small antialiased scanline rasterizer is added to the canvas.
   *Pros:* drops FreeType; full shaping.
   *Cons:* a few hundred lines of our own rasterizer to write, test, and maintain; no hinting, so small text is blurrier; still requires HarfBuzz.
4. **`stb_truetype`** (public domain / MIT, single header).
   *Pros:* tiny; no build system.
   *Cons:* basic antialiasing with no hinting; only simple pair kerning; no shaping. Its README warns that it is not safe for untrusted font files.
5. **`libschrift`** (ISC, ~1.5k lines of C).
   *Pros:* very small and readable.
   *Cons:* TrueType outlines only, legacy `kern` table only (no kerning with modern fonts), no shaping, small user base.

### Default UI font

1. **Inter** (SIL OFL 1.1). Neo-grotesque designed for screens, visually close to Segoe UI. Wide Latin/Greek/Cyrillic coverage, extensive `GPOS` kerning, static and variable builds.
2. **Noto Sans** (SIL OFL 1.1). Covers almost every script, but is larger and less like Windows 11.
3. **Open Sans / Selawik** (Apache-2.0 / OFL). Selawik is Microsoft's metric-compatible Segoe UI substitute, but its character set and weights are limited and it is rarely updated.

For a monospace font (terminal, later phases): **Cascadia Code / Cascadia Mono** (SIL OFL 1.1), Microsoft's Windows Terminal font.

## Decision

Use **FreeType + HarfBuzz** (option 1), both pinned and built statically with `musl-gcc` from SHA-256-verified tarballs, as for mbedTLS:

- **FreeType** is built with only the modules we need (`truetype`, `cff`, `sfnt`, `smooth`, `psnames`, variable-font support) and without `zlib`/`bzip2`/`png`/`brotli` or HarfBuzz integration, which avoids the FreeType↔HarfBuzz circular dependency.
- **HarfBuzz** is built from its `harfbuzz.cc` amalgamation with our C++ flags, using its built-in OpenType font functions (`hb-ot`). Whether to build with `HB_LEAN` is decided in 7.6 from measured size.

The default UI font is **Inter** (Regular and SemiBold static TTFs, matching the weights Windows 11 uses). **Cascadia Mono** is the monospace font. Fonts are installed to `/usr/share/fonts/` with their OFL license files.

## Consequences

- 7.6 can meet "antialiasing, kerning, line layout" with standard tools, and complex scripts work without later rework.
- Adds two pinned build dependencies (`scripts/build-freetype.sh`, `scripts/build-harfbuzz.sh` or one combined script) and their CI cache entries. The added size per static graphical binary must be measured and recorded in `docs/12-graphics.md`.
- Adds font files and OFL license texts to the image, and a new `/usr/share/fonts` entry in `docs/09-filesystem-layout.md`.
- No fontconfig for now: the fallback chain (Inter → Noto for missing scripts, added when needed) is a fixed list of paths. Revisit when Phase 8 brings third-party apps that expect fontconfig.
- When the system moves to dynamic linking for apps, FreeType and HarfBuzz become shared libraries that we and third-party toolkits share, so the cost is paid once.
