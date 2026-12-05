# 0016: Mesa GPU build, dynamic linking, and CI testing

- **Status:** Proposed
- **Date:** 2026-12-05
- **Roadmap task:** 8.14 (follow-up to [ADR 0012](0012-gpu-acceleration.md))

## Context

[ADR 0012](0012-gpu-acceleration.md) committed WinLinux to adding a GPU composition backend in task **8.14** using **Mesa with EGL + OpenGL ES 2/3 on GBM** (`virgl`, `iris`, `radeonsi`) behind `comp::OutputBackend` ([`src/compositor/output.hpp`](../../src/compositor/output.hpp)), while keeping `gfx::Canvas` as the software fallback. [ADR 0012](0012-gpu-acceleration.md) and [`ROADMAP.md`](../../ROADMAP.md) require a follow-up decision record settling three build and infrastructure questions before adding Mesa dependencies and writing code:

1. **Dynamic linking layout:** All current WinLinux user-space binaries are statically linked with `musl` ([ADR 0003](0003-c-library.md), [ADR 0015](0015-third-party-wayland-client.md)). Mesa's GBM, EGL, and Gallium DRI drivers (`libgallium` / `*_dri.so`) are loaded via `dlopen()` at runtime, and `musl`'s `dlopen()` only works in dynamically linked executables (static `musl` binaries return an error on `dlopen()`). At the same time, `/bin/compositor` must still fall back cleanly to `DrmOutput` (`gfx::Canvas`) on hardware or QEMU configurations without a 3D driver (such as plain `virtio-gpu` or `bochs`).
2. **LLVM and Gallium driver selection:** Mesa's `virgl` (QEMU `virtio-gpu-gl`) and `iris` (Intel Gen8+) drivers build with `-Dllvm=disabled`. `radeonsi` (AMD) historically pulls in LLVM (tens of MiB of libraries and large build/cache times), and `kernel/minimal.config` currently enables `CONFIG_DRM_VIRTIO_GPU=y` and `CONFIG_DRM_I915=m` while leaving `CONFIG_DRM_AMDGPU` and `CONFIG_DRM_RADEON` disabled until real GPU hardware support in Phase 15 (`15.2`).
3. **CI testing without a host GPU:** GitHub Actions `ubuntu-24.04` runners have no `/dev/dri/renderD*` device. Probing `qemu-system-x86_64 -display egl-headless -device virtio-gpu-gl-pci` on a machine without `/dev/dri/renderD*` fails immediately (`egl: no drm render node available`), whereas `make test` in CI must remain deterministic and GPU-free.

Constraints:

- **Minimal RAM, CPU, and disk:** `build/initramfs.cpio.gz` is currently ~7.7 MiB and the root ext4 disk partition is 94 MiB.
- **Reproducible, pinned, SHA-256-verified builds:** `libdrm` and `mesa` should be built from pinned source archives with `musl` and cached in CI (matching `scripts/build-wayland.sh` and `scripts/build-havoc.sh`).
- **Software fallback parity:** plain `virtio-gpu` (`gfx::Canvas`) and `virtio-gpu-gl` (`virgl` EGL/GLES2) must render matching frames within the tolerance of `scripts/screenshot-compare.py`.
- **Owner approval required for new dependencies:** adding `meson`, `ninja`, Python (`mako`, `pyyaml`), `libdrm`, `mesa`, and (if chosen) `llvm` to WSL and CI requires explicit acceptance.

## Options considered

### 1. Dynamic linking layout

1. **Dynamic `/bin/compositor` (linked against `ld-musl-x86_64.so.1`) that `dlopen()`s `libgbm.so.1`, `libEGL.so.1`, and `libGLESv2.so.2` at runtime; all other binaries stay static (Recommended).**
   - `/lib/ld-musl-x86_64.so.1` (`libc.so` from `musl`) and Mesa's `.so` tree (`libdrm`, `libgbm`, `libEGL`, `libGLESv2`, `libglapi`/Gallium DRI drivers, shared `libexpat`/`libz`) are installed under `/lib` (symlinked from `/usr/lib`).
   - `/bin/compositor` is linked dynamically against `musl`'s `libc.so` (still `-fno-exceptions -fno-rtti -nostdinc++`, no `libstdc++.so` needed) and loads `libgbm`/`libEGL`/`libGLESv2` via `dlopen()` when `GbmOutput` probes a DRI device.
   - *Pros:* `/bin/compositor` still launches and falls back to `DrmOutput` (`gfx::Canvas`) even if Mesa `.so`s are missing, stripped from a minimal image, or fail to initialize; keeps `init`, `sh`, `devd`, core utilities, and `havoc` statically linked; prepares `/lib/ld-musl-x86_64.so.1` for GPU clients and `dmabuf` later.
   - *Cons:* requires a small `dlopen`/`dlsym` symbol table in the GPU output backend; `/bin/compositor` itself depends on `/lib/ld-musl-x86_64.so.1` being present in the rootfs.
2. **Dynamic `/bin/compositor` linked at build time against `-lgbm -lEGL -lGLESv2`.**
   - *Pros:* no `dlopen`/`dlsym` wrapper needed.
   - *Cons:* `/bin/compositor` refuses to execute at all (`error loading shared libraries`) if any Mesa `.so` is omitted from a minimal initramfs, even when running in software mode.
3. **Keep `/bin/compositor` static and move GPU composition into a separate dynamically-linked helper process.**
   - *Cons:* breaks the in-process `comp::OutputBackend` seam and adds extra IPC/fd-passing latency to every frame.

### 2. LLVM and Gallium drivers (`virgl`, `iris`, `radeonsi`)

1. **Build Mesa without LLVM (`-Dllvm=disabled`) with `virgl,iris`, plus `radeonsi` only if Meson builds it cleanly without LLVM (otherwise defer `radeonsi` + LLVM to `15.2`) (Recommended).**
   - Modern Mesa supports `-Dllvm=disabled` for `virgl` and `iris`, and uses ACO for AMD shaders (or auto-disables `amd-use-llvm` depending on Mesa version/options). If `radeonsi` in the pinned Mesa release requires LLVM, deferring `radeonsi` + LLVM to Phase 15 (`15.2`, when `CONFIG_DRM_AMDGPU`/`CONFIG_DRM_RADEON` are actually enabled in `kernel/minimal.config`) avoids tens of MiB of LLVM libraries in the initramfs today.
   - *Pros:* dramatically smaller initramfs/disk footprint, much faster `build-mesa.sh` builds and smaller CI caches, and zero LLVM dependency in WSL/CI for Phase 8.
   - *Cons:* if `radeonsi` requires LLVM in the pinned Mesa version, AMD hardware acceleration waits until `15.2` (not testable in QEMU anyway).
2. **Include LLVM (`-Dllvm=enabled`) and build `virgl,iris,radeonsi` (plus optionally `llvmpipe`).**
   - *Pros:* enables full LLVM-backed `radeonsi` immediately.
   - *Cons:* adds LLVM cross/musl build complexity, tens of MiB to `/usr/lib` (likely requiring rootfs/initramfs splitting or larger disk image), and heavy CI compile/cache weight before any AMD kernel driver is even enabled.

### 3. CI and local testing strategy

1. **Software fallback tests in CI + host GLES2 renderer test + conditional QEMU `virtio-gpu-gl` test (Recommended).**
   - CI (`make test`) continues running `test-screenshots.sh`, `test-compositor.sh`, `test-thirdparty.sh`, and `test-compositor-service.sh` on plain `-vga virtio` (`virtio-gpu`, software `gfx::Canvas` fallback) for deterministic reference screenshots.
   - A new host unit test exercises the GLES2 composition shaders, blending (`GL_ONE, GL_ONE_MINUS_SRC_ALPHA`), damage-rect scissor/blit, and `OutputBackend` contract on the host using Mesa's software GL / `EGL_PLATFORM=surfaceless` (`LIBGL_ALWAYS_SOFTWARE=1`), plus a QEMU boot check verifying dynamic linking (`ld-musl-x86_64.so.1`), `dlopen()` of Mesa, and clean fallback to `gfx::Canvas` on plain `virtio-gpu`.
   - Full end-to-end QEMU `-device virtio-gpu-gl` (`virgl`) screenshot comparison runs whenever a host DRM render node (`/dev/dri/renderD*`) is available (or in a dedicated script `scripts/test-compositor-gl.sh`), and prints a clear skip notice in render-node-less CI runners. (As an optional follow-up, we can evaluate `xvfb-run` + `-display gtk,gl=on` / `sdl,gl=on` if headless software-GL virgl proves stable in `ubuntu-24.04`.)
   - *Pros:* CI stays fast, deterministic, and free of flaky host-GL failures; every code path in the GLES2 backend is still compiled and tested in CI; real `virgl` parity is verified end-to-end on hosts with a render node.
   - *Cons:* real `virgl` kernel/QEMU transport is tested locally (and optionally via `xvfb-run`) rather than on render-node-less CI runners by default.
2. **Require QEMU `virtio-gpu-gl` in `make test` via `xvfb-run` + `LIBGL_ALWAYS_SOFTWARE=1` (`sdl,gl=on` or `gtk,gl=on`).**
   - *Pros:* runs `virgl` inside QEMU on every CI push.
   - *Cons:* pulls Xvfb/SDL/GTK GL stack and software `llvmpipe` on the CI host into headless tests, risking slowness and host-driver flakiness ([ADR 0012](0012-gpu-acceleration.md) noted `virglrenderer` flakiness in CI).

## Decision

**Proposed (pending project owner acceptance):**

1. **Dynamic linking:** option **1.1** — dynamically link `/bin/compositor` against `/lib/ld-musl-x86_64.so.1` (`libc.so`) and `dlopen()` `libgbm.so.1`, `libEGL.so.1`, and `libGLESv2.so.2` at runtime; keep `init`, `sh`, `devd`, core utilities, and `havoc` statically linked.
2. **LLVM & drivers:** option **2.1** — build pinned `libdrm` + `mesa` with `-Dllvm=disabled` (`virgl,iris`, plus `radeonsi` only if it builds without LLVM; otherwise defer `radeonsi` + LLVM to `15.2` with `CONFIG_DRM_AMDGPU`).
3. **CI testing:** option **3.1** — keep `make test` in CI on plain `virtio-gpu` (`gfx::Canvas` fallback) plus a host GLES2 backend test (`EGL_PLATFORM=surfaceless` / `LIBGL_ALWAYS_SOFTWARE=1`) and QEMU dynamic-load/fallback check, while running full `-device virtio-gpu-gl` `virgl` screenshot parity whenever a host DRM render node is present (and optionally enabling `xvfb-run` in CI only if verified flake-free).

## Consequences

- **New build tools (owner approval needed before 8.14 implementation):** `meson`, `ninja`, `python3-mako`, `python3-yaml` (plus `pkg-config` / `glslang` or `mesa` build prerequisites as needed) in WSL and `.github/workflows/ci.yml`.
- **New pinned source archives:** `libdrm` and `mesa` compiled against `musl` into `build/mesa/` (and cached in CI alongside `~/.cache/winlinux-mesa`), installing `/lib/ld-musl-x86_64.so.1` and the required `.so` libraries into the root filesystem.
- **Image size:** adding Mesa shared libraries increases `build/initramfs.cpio.gz` and `build/winlinux.img` by several MiB; `scripts/build-disk.sh` (94 MiB root partition) and initramfs packaging must be checked so both stay comfortable.
- **Compositor backend & dmabuf readiness:** `src/compositor/gbm_output.{hpp,cpp}` implements `comp::OutputBackend` over GBM + EGL + GLES2 (uploading `wl_shm` textures with `glTexImage2D`/`glTexSubImage2D` and enabling `zwp_linux_dmabuf_v1` for GPU clients when `EGL_EXT_image_dma_buf_import` is present), with seamless fallback to `DrmOutput` (`gfx::Canvas`).
