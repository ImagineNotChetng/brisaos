#ifndef WINLINUX_GFX_DRM_H
#define WINLINUX_GFX_DRM_H

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <stddef.h>
#include <stdint.h>

#define DRM_DEFAULT_DEVICE "/dev/dri/card0"

/* Kernel enum drm_connector_status value for a connected output. */
#define DRM_CONN_CONNECTED 1u

struct drm_fb {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint64_t size;
    uint32_t handle;
    uint32_t fb_id;
    uint8_t *map;
};

struct drm_flip_event {
    uint64_t user_data;
    uint32_t sequence;
    uint32_t tv_sec;
    uint32_t tv_usec;
    uint32_t crtc_id;
};

struct drm_swapchain {
    struct drm_fb bufs[2];
    int front;
    uint64_t flip_count;
    uint32_t last_sequence;
    uint64_t last_time_us;
};

struct drm_device {
    int fd;
    uint32_t connector_id;
    uint32_t connector_type;
    uint32_t connector_type_id;
    uint32_t crtc_id;
    struct drm_mode_modeinfo mode;
    struct drm_mode_crtc saved_crtc;
    int saved_crtc_valid;
};

/* Parses a 6-hex-digit RGB color (optional leading '#' or "0x") into 0x00RRGGBB. */
int drm_parse_color(const char *str, uint32_t *out_xrgb);

/* Picks the preferred mode from an array, or the highest-resolution mode if none is preferred. */
int drm_select_preferred_mode(const struct drm_mode_modeinfo *modes, uint32_t count);

/* Picks a CRTC ID from crtc_ids matching the encoder's possible_crtcs bitmask. */
uint32_t drm_select_crtc_from_mask(const uint32_t *crtc_ids, uint32_t crtc_count,
                                   uint32_t possible_crtcs);

/* Fills an XRGB8888 dumb framebuffer with a solid 0x00RRGGBB color, respecting pitch. */
void drm_fb_fill_solid(struct drm_fb *fb, uint32_t xrgb);

/* Fills an axis-aligned rectangle in an XRGB8888 dumb framebuffer, clipped to fb bounds. */
void drm_fb_fill_rect(struct drm_fb *fb, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                      uint32_t xrgb);

/* Parses DRM events read from a DRM fd; returns 1 if a matching FLIP_COMPLETE is found, 0 if not,
 * or -1 on malformed input. want_user_data == 0 matches any flip event.
 */
int drm_parse_flip_events(const uint8_t *buf, size_t len, uint64_t want_user_data,
                          struct drm_flip_event *out);

/* Opens a DRM device, picks a connected connector, CRTC, and preferred mode. */
int drm_open(const char *path, struct drm_device *dev);

/* Allocates, registers (XRGB8888), and mmaps a dumb framebuffer. */
int drm_fb_create(int fd, uint32_t width, uint32_t height, struct drm_fb *fb);

/* Unmaps, removes, and destroys a dumb framebuffer. */
void drm_fb_destroy(int fd, struct drm_fb *fb);

/* Sets the CRTC to scan out fb using dev->mode. */
int drm_set_crtc(struct drm_device *dev, const struct drm_fb *fb);

/* Allocates two dumb buffers and sets CRTC to buffer 0 (front). */
int drm_swapchain_init(struct drm_device *dev, struct drm_swapchain *sc);

/* Returns the current off-screen back buffer ready for drawing. */
struct drm_fb *drm_swapchain_back(struct drm_swapchain *sc);

/* Submits a vblank-synced page flip to the back buffer and waits for FLIP_COMPLETE. */
int drm_swapchain_flip(struct drm_device *dev, struct drm_swapchain *sc, int timeout_ms);

/* Destroys both dumb buffers owned by the swapchain. */
void drm_swapchain_destroy(struct drm_device *dev, struct drm_swapchain *sc);

/* Restores the CRTC configuration that was active when drm_open() ran. */
void drm_restore_crtc(struct drm_device *dev);

/* Restores the previous CRTC configuration (if not yet restored) and closes the DRM device. */
void drm_close(struct drm_device *dev);

#endif
