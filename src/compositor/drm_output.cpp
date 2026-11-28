#include "drm_output.hpp"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace comp {

DrmOutput::DrmOutput()
    : hotplug_fd_(-1),
      initialized_(false),
      in_frame_(false),
      flip_pending_(false),
      hw_cursor_(false),
      pending_cookie_(0) {
    memset(&dev_, 0, sizeof(dev_));
    dev_.fd = -1;
    dev_.preferred_mode_idx = -1;
    memset(&sc_, 0, sizeof(sc_));
    memset(name_, 0, sizeof(name_));
}

DrmOutput::~DrmOutput() {
    destroy();
}

bool DrmOutput::init(const char *dev_path, const char *mode_spec) {
    destroy();

    const char *path = (dev_path && dev_path[0]) ? dev_path : DRM_DEFAULT_DEVICE;
    if (drm_open(path, &dev_) < 0) {
        printf("[ERR] compositor: failed to open %s: %s\n", path, strerror(errno));
        return false;
    }

    if (mode_spec && mode_spec[0]) {
        uint32_t mw = 0, mh = 0, mhz = 0;
        if (drm_parse_mode_spec(mode_spec, &mw, &mh, &mhz) < 0) {
            printf("[ERR] compositor: invalid mode '%s' (expected WxH or WxH@HZ)\n", mode_spec);
            drm_close(&dev_);
            return false;
        }
        int idx = drm_find_mode(dev_.modes, dev_.mode_count, mw, mh, mhz);
        if (idx < 0) {
            printf("[ERR] compositor: mode '%s' not supported\n", mode_spec);
            drm_close(&dev_);
            return false;
        }
        drm_set_mode(&dev_, &dev_.modes[idx]);
    }

    if (drm_swapchain_init(&dev_, &sc_) < 0) {
        printf("[ERR] compositor: swapchain init failed: %s\n", strerror(errno));
        drm_close(&dev_);
        return false;
    }

    hotplug_fd_ = drm_open_hotplug_socket();
    snprintf(name_, sizeof(name_), "%s-%u", drm_connector_type_name(dev_.connector_type),
             dev_.connector_type_id);
    initialized_ = true;
    in_frame_ = false;
    flip_pending_ = false;
    hw_cursor_ = false;
    pending_cookie_ = 0;
    return true;
}

void DrmOutput::destroy() {
    if (hotplug_fd_ >= 0) {
        close(hotplug_fd_);
        hotplug_fd_ = -1;
    }
    if (initialized_) {
        drm_restore_crtc(&dev_);
        drm_swapchain_destroy(&dev_, &sc_);
        drm_close(&dev_);
        initialized_ = false;
    }
    in_frame_ = false;
    flip_pending_ = false;
    hw_cursor_ = false;
    pending_cookie_ = 0;
}

bool DrmOutput::s_begin_frame(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->initialized_ || self->flip_pending_) {
        return false;
    }
    struct drm_fb *back = drm_swapchain_back(&self->sc_);
    if (!back || !back->map) {
        return false;
    }
    self->in_frame_ = true;
    return true;
}

void DrmOutput::s_clear(void *ctx, gfx::Color color) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->in_frame_) {
        return;
    }
    struct drm_fb *back = drm_swapchain_back(&self->sc_);
    gfx::Canvas canvas(reinterpret_cast<uint32_t *>(back->map), static_cast<int32_t>(back->width),
                       static_cast<int32_t>(back->height), back->pitch);
    canvas.clear(color);
}

void DrmOutput::s_fill_rect(void *ctx, gfx::Rect rect, gfx::Color color) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->in_frame_) {
        return;
    }
    struct drm_fb *back = drm_swapchain_back(&self->sc_);
    gfx::Canvas canvas(reinterpret_cast<uint32_t *>(back->map), static_cast<int32_t>(back->width),
                       static_cast<int32_t>(back->height), back->pitch);
    canvas.fill_rect(rect, color);
}

SurfaceTexture DrmOutput::s_upload_shm(void *ctx, SurfaceTexture existing, const void *pixels,
                                       int32_t width, int32_t height, uint32_t stride_bytes,
                                       BufferFormat format, const gfx::Rect *damage) {
    (void)ctx;
    return soft_texture_upload(static_cast<SoftTexture *>(existing), pixels, width, height,
                               stride_bytes, format, damage);
}

void DrmOutput::s_destroy_texture(void *ctx, SurfaceTexture tex) {
    (void)ctx;
    soft_texture_destroy(static_cast<SoftTexture *>(tex));
}

void DrmOutput::s_blit_texture(void *ctx, SurfaceTexture tex, int32_t dst_x, int32_t dst_y,
                               const gfx::Rect *clip) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->in_frame_) {
        return;
    }
    struct drm_fb *back = drm_swapchain_back(&self->sc_);
    if (!back || !back->map) {
        return;
    }
    soft_texture_blit(reinterpret_cast<uint32_t *>(back->map), static_cast<int32_t>(back->width),
                      static_cast<int32_t>(back->height), back->pitch,
                      static_cast<const SoftTexture *>(tex), dst_x, dst_y, clip);
}

void DrmOutput::s_draw_cursor(void *ctx, const gfx::Cursor &cursor, const gfx::Rect *clip) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->in_frame_) {
        return;
    }
    struct drm_fb *back = drm_swapchain_back(&self->sc_);
    gfx::Canvas canvas(reinterpret_cast<uint32_t *>(back->map), static_cast<int32_t>(back->width),
                       static_cast<int32_t>(back->height), back->pitch);
    if (clip) {
        canvas.set_clip(*clip);
    }
    cursor.draw_software(canvas);
}

bool DrmOutput::s_present(void *ctx, const gfx::Rect *damage, size_t damage_count,
                          bool *out_flip_pending) {
    (void)damage;
    (void)damage_count;
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->in_frame_ || self->flip_pending_) {
        return false;
    }
    self->in_frame_ = false;
    uint64_t cookie = 0;
    if (drm_swapchain_flip_async(&self->dev_, &self->sc_, &cookie) < 0) {
        return false;
    }
    self->flip_pending_ = true;
    self->pending_cookie_ = cookie;
    if (out_flip_pending) {
        *out_flip_pending = true;
    }
    return true;
}

bool DrmOutput::s_handle_page_flip(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->initialized_) {
        return false;
    }
    int done = drm_swapchain_handle_flip_event(&self->dev_, &self->sc_, self->pending_cookie_);
    if (done > 0) {
        self->flip_pending_ = false;
        self->pending_cookie_ = 0;
        return true;
    }
    return false;
}

bool DrmOutput::s_handle_hotplug(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->initialized_ || self->hotplug_fd_ < 0) {
        return false;
    }
    if (drm_poll_hotplug(self->hotplug_fd_) <= 0) {
        return false;
    }
    if (drm_refresh_modes(&self->dev_) < 0 || self->dev_.preferred_mode_idx < 0) {
        return false;
    }
    const struct drm_mode_modeinfo *pref = &self->dev_.modes[self->dev_.preferred_mode_idx];
    if (drm_modes_equal(pref, &self->dev_.mode)) {
        return false;
    }
    if (drm_swapchain_resize(&self->dev_, &self->sc_, pref, 0x00121c2eu) < 0) {
        return false;
    }
    self->flip_pending_ = false;
    self->pending_cookie_ = 0;
    self->in_frame_ = false;
    return true;
}

int DrmOutput::s_drm_fd(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    return self->initialized_ ? self->dev_.fd : -1;
}

int DrmOutput::s_hotplug_fd(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    return self->initialized_ ? self->hotplug_fd_ : -1;
}

OutputInfo DrmOutput::s_info(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    OutputInfo info{};
    if (!self->initialized_) {
        return info;
    }
    info.width = static_cast<int32_t>(self->dev_.mode.hdisplay);
    info.height = static_cast<int32_t>(self->dev_.mode.vdisplay);
    info.refresh_hz = drm_mode_refresh_hz(&self->dev_.mode);
    info.mm_width = self->dev_.mm_width;
    info.mm_height = self->dev_.mm_height;
    info.flip_count = self->sc_.flip_count;
    info.hw_cursor = self->hw_cursor_;
    snprintf(info.name, sizeof(info.name), "%s", self->name_);
    return info;
}

bool DrmOutput::s_attach_cursor(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->initialized_ || !cursor) {
        return false;
    }
    if (!cursor->attach_drm(&self->dev_, mode)) {
        self->hw_cursor_ = false;
        return false;
    }
    self->hw_cursor_ = cursor->using_hardware();
    return true;
}

void DrmOutput::s_detach_cursor(void *ctx, gfx::Cursor *cursor) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (cursor) {
        cursor->detach_drm();
    }
    self->hw_cursor_ = false;
}

Output DrmOutput::output() {
    static const OutputBackend ops = {
        &DrmOutput::s_begin_frame,
        &DrmOutput::s_clear,
        &DrmOutput::s_fill_rect,
        &DrmOutput::s_upload_shm,
        &DrmOutput::s_destroy_texture,
        &DrmOutput::s_blit_texture,
        &DrmOutput::s_draw_cursor,
        &DrmOutput::s_present,
        &DrmOutput::s_handle_page_flip,
        &DrmOutput::s_handle_hotplug,
        &DrmOutput::s_drm_fd,
        &DrmOutput::s_hotplug_fd,
        &DrmOutput::s_info,
        &DrmOutput::s_attach_cursor,
        &DrmOutput::s_detach_cursor,
    };
    return Output(&ops, this);
}

} // namespace comp
