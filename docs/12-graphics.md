# Graphics Foundation

This document covers WinLinux's direct kernel graphics stack (roadmap Phase 7): talking directly to Linux DRM/KMS without X11 or external display libraries, and building the C++ 2D rendering primitives used by later phases.

---

## DRM/KMS Layer (`src/gfx/drm.c`)

WinLinux talks directly to `/dev/dri/card0` through the kernel's DRM UAPI headers (`<drm/drm.h>`, `<drm/drm_mode.h>`, symlinked into `build/uapi/drm/` by [`scripts/uapi-headers.sh`](../scripts/uapi-headers.sh)) rather than pulling in `libdrm`. The kernel configuration already enables `CONFIG_DRM`, `CONFIG_DRM_KMS_HELPER`, `CONFIG_DRM_VIRTIO_GPU`, `CONFIG_DRM_VIRTIO_GPU_KMS`, and `CONFIG_DRM_BOCHS`, and [`etc/devd.rules`](../etc/devd.rules) sets `0660` permissions on `/dev/dri/*`.

### Single-Buffer Modeset (7.1)

[`src/gfx/drm.h`](../src/gfx/drm.h) and [`src/gfx/drm.c`](../src/gfx/drm.c) implement the KMS setup path:

1. **Open and capability check (`drm_open`):** opens `/dev/dri/card0`, verifies `DRM_CAP_DUMB_BUFFER`, queries `DRM_IOCTL_MODE_GETRESOURCES`, and probes connectors via `DRM_IOCTL_MODE_GETCONNECTOR` to pick the first connected output with modes.
2. **Mode and CRTC selection:** selects the `DRM_MODE_TYPE_PREFERRED` mode (falling back to the largest resolution) and binds to the connector's active encoder/CRTC or the first compatible CRTC from `possible_crtcs`. Saves the current CRTC state with `DRM_IOCTL_MODE_GETCRTC`.
3. **Dumb buffer allocation (`drm_fb_create`):** calls `DRM_IOCTL_MODE_CREATE_DUMB` (32 bpp), registers it as an `XRGB8888` framebuffer (`depth=24, bpp=32`) via `DRM_IOCTL_MODE_ADDFB`, and maps it into user space via `DRM_IOCTL_MODE_MAP_DUMB` + `mmap()`.
4. **Scanout and cleanup (`drm_set_crtc`, `drm_restore_crtc`, `drm_fb_destroy`, `drm_close`):** draws into the mapped buffer respecting `pitch`, scans it out with `DRM_IOCTL_MODE_SETCRTC`, and restores the previous CRTC before destroying the framebuffer on exit.

### Test Program (`/bin/drmtest`)

[`src/gfx/drmtest.c`](../src/gfx/drmtest.c) is installed as `/bin/drmtest`:

```bash
drmtest [-d /dev/dri/card0] [-c RRGGBB] [-t SECONDS]
```

- `-c RRGGBB`: fills the entire screen with a solid `XRGB8888` color (default `1e64c8`).
- `-t SECONDS`: holds the frame for `SECONDS` (default `3`; `0` waits until `SIGINT`/`SIGTERM`), then cleanly restores the text console.

---

## Testing

- **Host unit tests (`make unit-test`):** [`tests/test_gfx.c`](../tests/test_gfx.c) verifies hex color parsing, preferred mode selection, CRTC bitmask matching, and stride-aware framebuffer fills.
- **Headless QEMU DRM test ([`scripts/test-drm.sh`](../scripts/test-drm.sh)):** boots QEMU with `-display none -vga virtio`, checks `/dev/dri/card0`, runs `drmtest -c 1188ee -t 0`, captures the scanned-out framebuffer via the QEMU monitor's `screendump` command, verifies the PPM dimensions and solid color pixels, interrupts cleanly with `Ctrl+C`, and checks timed exit.
