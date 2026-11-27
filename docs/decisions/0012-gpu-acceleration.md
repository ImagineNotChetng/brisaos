# 0012: GPU acceleration strategy

- **Status:** Accepted
- **Date:** 2026-11-27
- **Roadmap task:** 7.10

## Context

The graphics stack (Phase 7, [`docs/12-graphics.md`](../12-graphics.md)) renders everything on the CPU: `gfx::Canvas` draws into DRM dumb buffers that are page-flipped on vblank, text goes through FreeType + HarfBuzz ([0009](0009-font-rendering.md)), and the cursor uses the hardware cursor plane when available (7.9). Task 7.10 asks whether to add GPU acceleration through Mesa (EGL + OpenGL ES or Vulkan) on `virtio-gpu` and real GPUs, keeping the software renderer as a fallback.

Constraints:

- **Minimal RAM, CPU, and disk** is a project goal. `initramfs.cpio.gz` is ~6.3 MiB and the root partition is 94 MiB.
- **Everything is a static `musl` binary** ([0003](0003-c-library.md)). Mesa's EGL, GBM, and drivers are built as shared libraries (drivers are loaded at run time), so adopting Mesa means shipping a dynamic loader (`ld-musl-x86_64.so.1`), `libdrm`, and `.so` files for GPU programs.
- **Build tooling:** Mesa and `libdrm` build only with `meson` + `ninja` + Python (`mako`, `pyyaml`) plus `bison`/`flex`, none of which the WSL or CI environments install today. `llvmpipe` (Mesa's fast software renderer) and, historically, `radeonsi` also need LLVM (tens of MiB).
- **Testing:** GitHub Actions runners have no GPU. Accelerated `virtio-gpu` in QEMU (`-device virtio-gpu-gl`, virgl) needs host OpenGL through `virglrenderer`; Vulkan (`venus`) also needs host Vulkan and blob resources. Headless screenshot tests (7.11, 7.12) and `make test` must keep working in CI.
- **Upcoming needs:** the compositor (Phase 8) needs damage tracking with ~0% idle CPU (8.4), not raw fill rate. The heaviest planned effect is Mica/Acrylic translucency (9.6) plus animations (9.7). Mica samples a blurred *wallpaper*, which can be blurred once and cached. Acrylic blurs live content and is the first effect likely to need a GPU. Real GPU support is scheduled separately as 15.2, and dmabuf client buffers come "later" in 8.3.
- **8.1 (Wayland or custom protocol) is still open.** GPU clients, dmabuf, and EGL platform choice (GBM vs. Wayland) depend on it.

## Options considered

1. **Defer Mesa: stay software-only for Phases 7–9, behind a renderer seam.**
   Keep `gfx::Canvas` + dumb buffers + hardware cursor plane as the only backend. Make sure the compositor (8.2–8.4) talks to the screen through a small interface (render target + present + damage) so a GPU backend can be added without touching clients. Revisit when a measurable trigger fires (see Decision).
   *Pros:* zero new dependencies, build tools, or dynamic linking; the system stays all-static and CI stays GPU-free; work goes into damage tracking, which matters more for idle CPU and battery than GPU fill rate; avoids choosing EGL platforms before 8.1 is decided.
   *Cons:* full-screen animations and Acrylic-style live blur at high resolutions may be CPU-heavy; no OpenGL/Vulkan for third-party apps until the trigger; moving to GPU later means work in the compositor's output path.
2. **Mesa now: EGL + OpenGL ES 2/3 on GBM, gallium drivers `virgl` + `iris`, `softpipe` fallback, no LLVM.**
   *Pros:* real acceleration on QEMU (virgl) and Intel; GLES 2 is the most widely supported API on old and virtual hardware; avoids LLVM.
   *Cons:* adds `meson`/`ninja`/Python/`bison`/`flex` to WSL and CI, `libdrm`, a dynamic loader, and several MiB of shared libraries; breaks the all-static model; AMD (`radeonsi`) may still need LLVM; virgl in CI needs host GL through `virglrenderer` (slow, an extra source of flaky tests); EGL platform choice is made before 8.1.
3. **Mesa now with Vulkan (`venus` on `virtio-gpu`, `anv` on Intel, `radv` on AMD).**
   *Pros:* modern explicit API, no LLVM for `radv`/`anv`, good base for future gaming support.
   *Cons:* everything in option 2, plus far more renderer code (explicit memory, synchronization, pipelines) for a 2D desktop; `venus` needs a recent QEMU with blob resources and host Vulkan, which CI runners lack; no software Vulkan fallback without `lavapipe` (LLVM).
4. **Mesa with `llvmpipe` as the universal fallback instead of `gfx::Canvas`.**
   *Pros:* one GL code path on every machine.
   *Cons:* LLVM adds tens of MiB to the image and a large build-time cost; throws away the tested `gfx::Canvas` renderer; GL context setup costs more RAM than drawing into a dumb buffer.

## Decision

**Software now, GPU committed for Phase 8:** option 1 for Phase 7, followed by option 2 as a scheduled task (8.14), not a conditional one.

- **Now (7.10–7.13):** do not adopt Mesa. `gfx::Canvas` + dumb buffers + hardware cursor plane stay the only backend, so 7.11 and 7.12 produce deterministic QEMU `screendump` output in a GPU-free CI.
- **Phase 8:** the compositor's output path (8.2–8.4) is written from the start against a small render target/present/damage interface with two implementations in mind: software (`gfx::Canvas`) and GPU.
- **Task 8.14, after 8.1 and before 9.6/9.7:** add a GPU composition backend using **Mesa with EGL + OpenGL ES 2/3 on GBM**, gallium drivers `virgl` (QEMU), `iris` (Intel), and `radeonsi` (AMD), without `llvmpipe`. The exact build (LLVM for `radeonsi`, dynamic linking layout, CI testing) goes in a follow-up record written when 8.14 starts, once 8.1 has fixed the client protocol.
- **Fallback:** `gfx::Canvas` stays as the renderer for machines without a usable GPU driver and for CI. There, Acrylic degrades to a flat translucent tint without live blur (as Windows does in battery saver), and animations may drop frames but stay correct.

A Windows 11-inspired desktop is a project requirement. Static rendering quality (anti-aliased rounded corners, shaped text, SVG icons, alpha) is the same on CPU and GPU, but live Acrylic blur and window animations at the monitor's refresh rate on 1440p/4K, 120–144 Hz real hardware are not realistic on the CPU. GPU composition is therefore required for the target look, not an optional extra. Vulkan is not used for the desktop: it needs much more renderer code for 2D composition and has weaker QEMU/CI support; it can be revisited later for gaming.

## Consequences

- No new dependencies, build tools, dynamic linking, or image size during Phase 7; CI stays unchanged until 8.14.
- 8.2–8.4 must keep the output backend behind one interface and avoid assumptions that only hold for CPU-mapped buffers (e.g. reading back the front buffer, drawing directly into scanout memory).
- 8.14 brings `meson`, `ninja`, Python (`mako`, `pyyaml`), `bison`, `flex`, `libdrm`, and Mesa into WSL and CI, plus a dynamic loader (`ld-musl-x86_64.so.1`) and shared libraries under `/usr/lib` for GPU programs. Other programs stay static. The image grows by several MiB.
- GPU paths need their own tests: CI keeps using the software backend for reference screenshots, and the GPU backend is tested in QEMU with `virtio-gpu-gl` (virgl through the host's `virglrenderer` and software GL), or kept as a local-only test if that proves unreliable in CI.
- 9.6 designs Mica as a cached, pre-blurred wallpaper (cheap on both backends) and Acrylic as live blur on the GPU backend, with the flat-tint fallback in software.
- 15.2 (real GPU support) then covers driver/firmware packaging and hardware testing, not the renderer itself.
