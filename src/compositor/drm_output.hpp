#ifndef WINLINUX_COMPOSITOR_DRM_OUTPUT_HPP
#define WINLINUX_COMPOSITOR_DRM_OUTPUT_HPP

#include "drm.h"
#include "output.hpp"

namespace comp {

/* Software-rendered DRM/KMS output backend owning /dev/dri/card0 and its swapchain. */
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
    void destroy();

    Output output();

    bool initialized() const { return initialized_; }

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

    struct drm_device dev_;
    struct drm_swapchain sc_;
    int hotplug_fd_;
    bool initialized_;
    bool in_frame_;
    bool flip_pending_;
    bool hw_cursor_;
    uint64_t pending_cookie_;
    char name_[32];
};

} // namespace comp

#endif
