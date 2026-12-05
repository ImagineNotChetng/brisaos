#ifndef WINLINUX_GFX_DRM_H
#define WINLINUX_GFX_DRM_H

#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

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

struct drm_cursor {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint64_t size;
    uint32_t handle;
    uint8_t *map;
    int32_t hot_x;
    int32_t hot_y;
    int visible;
    int use_cursor2;
};

struct drm_device {
    int fd;
    int shared_fd; /* non-zero if fd is borrowed/shared across multiple outputs */
    uint32_t connector_id;
    uint32_t connector_type;
    uint32_t connector_type_id;
    uint32_t mm_width;
    uint32_t mm_height;
    uint32_t crtc_id;
    struct drm_mode_modeinfo *modes;
    uint32_t mode_count;
    int preferred_mode_idx;
    struct drm_mode_modeinfo mode;
    struct drm_mode_crtc saved_crtc;
    int saved_crtc_valid;
};

/* Parses a 6-hex-digit RGB color (optional leading '#' or "0x") into 0x00RRGGBB. */
int drm_parse_color(const char *str, uint32_t *out_xrgb);

/* Returns a human-readable connector type prefix (e.g. "Virtual", "HDMI-A", "DP"). */
const char *drm_connector_type_name(uint32_t connector_type);

/* Returns a mode's refresh rate in Hz (uses vrefresh or computes from clock/totals). */
uint32_t drm_mode_refresh_hz(const struct drm_mode_modeinfo *mode);

/* Parses "WxH" or "WxH@HZ" into width, height, and optional refresh rate (0 if omitted). */
int drm_parse_mode_spec(const char *spec, uint32_t *out_w, uint32_t *out_h, uint32_t *out_hz);

/* Picks the preferred mode from an array, or the highest-resolution mode if none is preferred. */
int drm_select_preferred_mode(const struct drm_mode_modeinfo *modes, uint32_t count);

/* Finds a mode matching WxH (and HZ if hz > 0, else preferred or highest refresh). */
int drm_find_mode(const struct drm_mode_modeinfo *modes, uint32_t count, uint32_t w, uint32_t h,
                  uint32_t hz);

/* Returns 1 if two modes describe the same resolution and timings, 0 otherwise. */
int drm_modes_equal(const struct drm_mode_modeinfo *a, const struct drm_mode_modeinfo *b);

/* Picks a CRTC ID from crtc_ids matching the encoder's possible_crtcs bitmask. */
uint32_t drm_select_crtc_from_mask(const uint32_t *crtc_ids, uint32_t crtc_count,
                                   uint32_t possible_crtcs);

/* Returns 1 if a NUL-separated kernel uevent buffer signals a DRM hotplug/mode change. */
int drm_is_hotplug_uevent(const char *buf, size_t len);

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

/* Opens a DRM device, picks a connected connector, CRTC, and preferred (native) mode. */
int drm_open(const char *path, struct drm_device *dev);

/* Opens a DRM device and populates all connected connectors (each with a unique CRTC) sharing one
 * fd. Only devs[0] owns the fd (devs[1..count-1].shared_fd = 1); close in reverse or via
 * drm_close_all(). Returns 0 on success (at least one connected output), -1 on error.
 */
int drm_open_all(const char *path, struct drm_device *devs, size_t max_devs, size_t *out_count);

/* Closes an array of devices opened by drm_open_all() cleanly (restoring CRTCs, closing fd once). */
void drm_close_all(struct drm_device *devs, size_t count);

/* Reads all available DRM_EVENT_FLIP_COMPLETE events from fd into out_events[0..max_events).
 * Returns the number of flip events read (>= 0), or -1 on fatal read error.
 */
int drm_read_flip_events(int fd, struct drm_flip_event *out_events, size_t max_events);

/* Completes a pending swapchain page flip from an already-read DRM flip event. */
void drm_swapchain_complete_flip(struct drm_swapchain *sc, const struct drm_flip_event *ev);

/* Re-probes the connector and refreshes dev->modes and dev->preferred_mode_idx. */
int drm_refresh_modes(struct drm_device *dev);

/* Selects a mode as dev->mode (applied on the next drm_set_crtc or drm_swapchain_init). */
int drm_set_mode(struct drm_device *dev, const struct drm_mode_modeinfo *mode);

/* Opens a non-blocking netlink socket listening for kernel DRM hotplug uevents. */
int drm_open_hotplug_socket(void);

/* Drains pending kernel uevents on nl_fd; returns 1 if a DRM hotplug occurred, 0 otherwise. */
int drm_poll_hotplug(int nl_fd);

/* Allocates, registers (XRGB8888), and mmaps a dumb framebuffer. */
int drm_fb_create(int fd, uint32_t width, uint32_t height, struct drm_fb *fb);

/* Unmaps, removes, and destroys a dumb framebuffer. */
void drm_fb_destroy(int fd, struct drm_fb *fb);

/* Sets the CRTC to scan out fb using dev->mode. */
int drm_set_crtc(struct drm_device *dev, const struct drm_fb *fb);

/* Allocates two dumb buffers and sets CRTC to buffer 0 (front). */
int drm_swapchain_init(struct drm_device *dev, struct drm_swapchain *sc);

/* Dynamically switches CRTC and swapchain buffers to new_mode without destroying active scanout. */
int drm_swapchain_resize(struct drm_device *dev, struct drm_swapchain *sc,
                         const struct drm_mode_modeinfo *new_mode, uint32_t fill_color);

/* Returns the current off-screen back buffer ready for drawing. */
struct drm_fb *drm_swapchain_back(struct drm_swapchain *sc);

/* Submits a vblank-synced page flip to the back buffer and waits for FLIP_COMPLETE. */
int drm_swapchain_flip(struct drm_device *dev, struct drm_swapchain *sc, int timeout_ms);

/* Submits an asynchronous vblank-synced page flip without blocking; writes cookie if non-NULL. */
int drm_swapchain_flip_async(struct drm_device *dev, struct drm_swapchain *sc,
                             uint64_t *out_cookie);

/* Reads one batch of DRM events from dev->fd and completes the pending swapchain flip if matched.
 * Returns 1 if expected_cookie (or any flip when 0) completed, 0 if not yet, or -1 on error.
 */
int drm_swapchain_handle_flip_event(struct drm_device *dev, struct drm_swapchain *sc,
                                    uint64_t expected_cookie);

/* Destroys both dumb buffers owned by the swapchain. */
void drm_swapchain_destroy(struct drm_device *dev, struct drm_swapchain *sc);

/* Restores the CRTC configuration that was active when drm_open() ran. */
void drm_restore_crtc(struct drm_device *dev);

/* Restores the saved CRTC temporarily (e.g. VT switch) without clearing saved_crtc_valid. */
int drm_suspend_crtc(struct drm_device *dev);

/* Re-applies the swapchain's active front buffer to dev's CRTC after VT acquire. */
int drm_resume_crtc(struct drm_device *dev, const struct drm_swapchain *sc);

/* Drops DRM master privileges on fd so fbcon or another VT can own display scanout. */
int drm_drop_master(int fd);

/* Re-acquires DRM master privileges on fd when returning to the graphical VT. */
int drm_set_master(int fd);

/* Restores the previous CRTC configuration (if not yet restored), frees modes, and closes fd. */
void drm_close(struct drm_device *dev);

/* Converts straight-alpha ARGB8888 to premultiplied ARGB8888 for DRM hardware cursor planes. */
uint32_t drm_argb_premultiply(uint32_t argb);

/* Clears a DRM cursor dumb buffer and copies+premultiplies an ARGB8888 image into it. */
void drm_cursor_blit_argb(struct drm_cursor *cur, const uint32_t *argb, uint32_t w, uint32_t h);

/* Allocates and mmaps a hardware cursor dumb buffer sized to DRM_CAP_CURSOR_WIDTH/HEIGHT. */
int drm_cursor_init(struct drm_device *dev, struct drm_cursor *cur);

/* Uploads an ARGB8888 cursor image + hotspot to the CRTC hardware cursor plane. */
int drm_cursor_set_image(struct drm_device *dev, struct drm_cursor *cur, const uint32_t *argb,
                         uint32_t w, uint32_t h, int32_t hot_x, int32_t hot_y);

/* Moves the hardware cursor so its hotspot sits at display coordinate (x, y). */
int drm_cursor_move(struct drm_device *dev, struct drm_cursor *cur, int32_t x, int32_t y);

/* Hides the hardware cursor plane (sets handle=0). */
int drm_cursor_hide(struct drm_device *dev, struct drm_cursor *cur);

/* Hides, unmaps, and destroys the hardware cursor dumb buffer. */
void drm_cursor_destroy(struct drm_device *dev, struct drm_cursor *cur);

#ifdef __cplusplus
}
#endif

#endif
