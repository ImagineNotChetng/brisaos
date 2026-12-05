#ifndef WINLINUX_COMPOSITOR_DRM_OUTPUT_HPP
#define WINLINUX_COMPOSITOR_DRM_OUTPUT_HPP

#include "drm.h"
#include "output.hpp"

#include <stddef.h>
#include <stdint.h>

namespace comp {

constexpr size_t DRM_MAX_OUTPUTS = 8;

/* Per-output CLI mode, placement, and scale override parsed from -o and -S flags. */
struct OutputModeSpec {
    char name[32];     /* empty -> matches primary output */
    char mode_str[32]; /* empty -> keep preferred mode */
    bool has_pos;
    int32_t x;
    int32_t y;
    uint32_t scale_120; /* 0 -> unset (default 120 = 100%) */
};

/* Parses "[NAME:]WxH[@HZ][+X+Y]" or "NAME:+X+Y" into OutputModeSpec. */
bool parse_output_mode_spec(const char *arg, OutputModeSpec *out);

/* Parses a scale string ("1", "1.25", "1.5", "2", "100%", "125%", "150%", "200%") into 1/120ths. */
bool parse_scale_120(const char *s, uint32_t *out_scale_120);

/* Parses "[NAME:]SCALE" into OutputModeSpec (scale_120 populated, mode_str empty). */
bool parse_output_scale_spec(const char *arg, OutputModeSpec *out);

class DrmOutputManager;

/* Software-rendered DRM/KMS output backend owning one connector/CRTC and its swapchain. */
class DrmOutput {
  public:
    DrmOutput();
    ~DrmOutput();

    DrmOutput(const DrmOutput &) = delete;
    DrmOutput &operator=(const DrmOutput &) = delete;

    /* Opens dev_path (NULL -> /dev/dri/card0), optionally picks mode_spec (WxH[@HZ]), and inits
     * the double-buffered swapchain + hotplug netlink listener.
     */
    bool init(const char *dev_path, const char *mode_spec);

    /* Initializes this output from an already-opened drm_device managed by DrmOutputManager. */
    bool init_managed(const struct drm_device &dev, const char *mode_spec, DrmOutputManager *mgr,
                      int hotplug_fd);
    void destroy();

    Output output();

    bool initialized() const { return initialized_; }
    const char *name() const { return name_; }
    uint32_t crtc_id() const { return dev_.crtc_id; }
    uint64_t pending_cookie() const { return pending_cookie_; }

    /* Called by DrmOutputManager when a matching FLIP_COMPLETE event arrives on the shared fd. */
    void mark_flip_completed(const struct drm_flip_event &ev);
    bool refresh_mode_from_hotplug();

  private:
    static bool s_begin_frame(void *ctx);
    static void s_clear(void *ctx, gfx::Color color);
    static void s_fill_rect(void *ctx, gfx::Rect rect, gfx::Color color);
    static SurfaceTexture s_upload_shm(void *ctx, SurfaceTexture existing, const void *pixels,
                                       int32_t width, int32_t height, uint32_t stride_bytes,
                                       BufferFormat format, const gfx::Rect *damage);
    static void s_destroy_texture(void *ctx, SurfaceTexture tex);
    static void s_blit_texture(void *ctx, SurfaceTexture tex, int32_t dst_x, int32_t dst_y,
                               const gfx::Rect *clip);
    static void s_blit_texture_scaled(void *ctx, SurfaceTexture tex, gfx::Rect src_rect,
                                      gfx::Rect dst_rect, const gfx::Rect *clip);
    static void s_draw_cursor(void *ctx, const gfx::Cursor &cursor, const gfx::Rect *clip);
    static bool s_present(void *ctx, const gfx::Rect *damage, size_t damage_count,
                          bool *out_flip_pending);
    static bool s_handle_page_flip(void *ctx);
    static bool s_handle_hotplug(void *ctx);
    static int s_drm_fd(void *ctx);
    static int s_hotplug_fd(void *ctx);
    static OutputInfo s_info(void *ctx);
    static bool s_attach_cursor(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode);
    static void s_detach_cursor(void *ctx, gfx::Cursor *cursor);
    static void s_suspend(void *ctx);
    static bool s_resume(void *ctx);

    struct drm_device dev_;
    struct drm_swapchain sc_;
    DrmOutputManager *mgr_;
    int hotplug_fd_;
    bool owns_hotplug_fd_;
    bool initialized_;
    bool in_frame_;
    bool flip_pending_;
    bool flip_completed_;
    bool hw_cursor_;
    uint64_t pending_cookie_;
    char name_[32];
};

/* Manages all connected DRM outputs on a single card, sharing the DRM fd and hotplug socket. */
class DrmOutputManager {
  public:
    DrmOutputManager();
    ~DrmOutputManager();

    DrmOutputManager(const DrmOutputManager &) = delete;
    DrmOutputManager &operator=(const DrmOutputManager &) = delete;

    /* Opens all connected monitors on dev_path, applies per-output specs and default side-by-side
     * arrangement, and initializes swapchains for each output.
     */
    bool init(const char *dev_path, const char *default_mode, const OutputModeSpec *specs,
              size_t spec_count);
    void destroy();

    size_t count() const { return count_; }
    Output output(size_t index);
    int32_t initial_x(size_t index) const { return index < count_ ? init_x_[index] : 0; }
    int32_t initial_y(size_t index) const { return index < count_ ? init_y_[index] : 0; }
    uint32_t initial_scale_120(size_t index) const {
        return index < count_ ? init_scale_120_[index] : 120u;
    }

    /* Drains all pending FLIP_COMPLETE events from the shared DRM fd and routes each by CRTC. */
    void pump_flip_events();

    /* Drains pending DRM hotplug uevents once across all outputs sharing hotplug_fd_. */
    bool poll_hotplug(const DrmOutput *out);

  private:
    DrmOutput outputs_[DRM_MAX_OUTPUTS];
    int32_t init_x_[DRM_MAX_OUTPUTS];
    int32_t init_y_[DRM_MAX_OUTPUTS];
    uint32_t init_scale_120_[DRM_MAX_OUTPUTS];
    size_t count_;
    int drm_fd_;
    int hotplug_fd_;
    bool hotplug_pending_[DRM_MAX_OUTPUTS];
};

} // namespace comp

#endif
