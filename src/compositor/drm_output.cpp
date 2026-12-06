#include "drm_output.hpp"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace comp {

namespace {

bool parse_signed_offset(const char *s, int32_t *out_x, int32_t *out_y) {
    if (!s || (*s != '+' && *s != '-')) {
        return false;
    }
    char *end1 = nullptr;
    long x = strtol(s, &end1, 10);
    if (!end1 || end1 == s || (*end1 != '+' && *end1 != '-') || x < -32768 || x > 32768) {
        return false;
    }
    char *end2 = nullptr;
    long y = strtol(end1, &end2, 10);
    if (!end2 || end2 == end1 || *end2 != '\0' || y < -32768 || y > 32768) {
        return false;
    }
    *out_x = static_cast<int32_t>(x);
    *out_y = static_cast<int32_t>(y);
    return true;
}

} // namespace

bool parse_output_mode_spec(const char *arg, OutputModeSpec *out) {
    if (!arg || !arg[0] || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));

    const char *rest = arg;
    const char *colon = strchr(arg, ':');
    if (colon) {
        size_t nlen = static_cast<size_t>(colon - arg);
        if (nlen == 0 || nlen >= sizeof(out->name)) {
            return false;
        }
        memcpy(out->name, arg, nlen);
        out->name[nlen] = '\0';
        rest = colon + 1;
        if (rest[0] == '\0') {
            return false;
        }
    }

    const char *pos_ptr = nullptr;
    for (const char *p = rest; *p != '\0'; p++) {
        if (*p == '+' || *p == '-') {
            pos_ptr = p;
            break;
        }
    }

    if (pos_ptr) {
        if (!parse_signed_offset(pos_ptr, &out->x, &out->y)) {
            return false;
        }
        out->has_pos = true;
        size_t mlen = static_cast<size_t>(pos_ptr - rest);
        if (mlen >= sizeof(out->mode_str)) {
            return false;
        }
        if (mlen > 0) {
            memcpy(out->mode_str, rest, mlen);
            out->mode_str[mlen] = '\0';
        }
    } else {
        size_t mlen = strlen(rest);
        if (mlen == 0 || mlen >= sizeof(out->mode_str)) {
            return false;
        }
        memcpy(out->mode_str, rest, mlen + 1);
    }

    if (out->mode_str[0] != '\0') {
        uint32_t w = 0, h = 0, hz = 0;
        if (drm_parse_mode_spec(out->mode_str, &w, &h, &hz) < 0) {
            return false;
        }
    }
    return out->mode_str[0] != '\0' || out->has_pos;
}

bool parse_scale_120(const char *s, uint32_t *out_scale_120) {
    if (!s || !s[0] || !out_scale_120) {
        return false;
    }
    size_t len = strlen(s);
    if (s[len - 1] == '%') {
        if (len < 2 || len > 5) {
            return false;
        }
        char buf[8];
        memcpy(buf, s, len - 1);
        buf[len - 1] = '\0';
        char *end = nullptr;
        long pct = strtol(buf, &end, 10);
        if (!end || *end != '\0' || pct < 100 || pct > 400) {
            return false;
        }
        *out_scale_120 = static_cast<uint32_t>((pct * 120 + 50) / 100);
        return true;
    }

    char *end = nullptr;
    long whole = strtol(s, &end, 10);
    if (!end || end == s || whole < 1 || whole > 4) {
        return false;
    }
    uint32_t frac_100 = 0;
    if (*end == '.') {
        const char *fp = end + 1;
        if (*fp < '0' || *fp > '9') {
            return false;
        }
        int digits = 0;
        long fval = 0;
        while (*fp >= '0' && *fp <= '9') {
            if (digits < 2) {
                fval = fval * 10 + (*fp - '0');
            }
            digits++;
            fp++;
        }
        if (*fp != '\0' || digits > 3) {
            return false;
        }
        if (digits == 1) {
            fval *= 10;
        }
        frac_100 = static_cast<uint32_t>(fval);
    } else if (*end != '\0') {
        return false;
    }

    uint32_t pct = static_cast<uint32_t>(whole) * 100u + frac_100;
    if (pct < 100u || pct > 400u) {
        return false;
    }
    *out_scale_120 = (pct * 120u + 50u) / 100u;
    return true;
}

bool parse_output_scale_spec(const char *arg, OutputModeSpec *out) {
    if (!arg || !arg[0] || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    const char *rest = arg;
    const char *colon = strchr(arg, ':');
    if (colon) {
        size_t nlen = static_cast<size_t>(colon - arg);
        if (nlen == 0 || nlen >= sizeof(out->name)) {
            return false;
        }
        memcpy(out->name, arg, nlen);
        out->name[nlen] = '\0';
        rest = colon + 1;
    }
    return parse_scale_120(rest, &out->scale_120);
}

DrmOutput::DrmOutput()
    : mgr_(nullptr),
      hotplug_fd_(-1),
      owns_hotplug_fd_(false),
      initialized_(false),
      in_frame_(false),
      flip_pending_(false),
      flip_completed_(false),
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
    struct drm_device dev;
    if (drm_open(path, &dev) < 0) {
        printf("[ERR] compositor: failed to open %s: %s\n", path, strerror(errno));
        return false;
    }

    int hfd = drm_open_hotplug_socket();
    if (!init_managed(dev, mode_spec, nullptr, hfd)) {
        if (hfd >= 0) {
            close(hfd);
        }
        return false;
    }
    owns_hotplug_fd_ = (hfd >= 0);
    return true;
}

bool DrmOutput::init_managed(const struct drm_device &dev, const char *mode_spec,
                             DrmOutputManager *mgr, int hotplug_fd) {
    destroy();
    dev_ = dev;
    mgr_ = mgr;
    hotplug_fd_ = hotplug_fd;
    owns_hotplug_fd_ = false;

    snprintf(name_, sizeof(name_), "%s-%u", drm_connector_type_name(dev_.connector_type),
             dev_.connector_type_id);

    if (mode_spec && mode_spec[0]) {
        uint32_t mw = 0, mh = 0, mhz = 0;
        if (drm_parse_mode_spec(mode_spec, &mw, &mh, &mhz) < 0) {
            printf("[ERR] compositor: invalid mode '%s' for %s (expected WxH or WxH@HZ)\n",
                   mode_spec, name_);
            drm_close(&dev_);
            return false;
        }
        int idx = drm_find_mode(dev_.modes, dev_.mode_count, mw, mh, mhz);
        if (idx < 0) {
            printf("[ERR] compositor: mode '%s' not supported on %s\n", mode_spec, name_);
            drm_close(&dev_);
            return false;
        }
        drm_set_mode(&dev_, &dev_.modes[idx]);
    }

    if (drm_swapchain_init(&dev_, &sc_) < 0) {
        printf("[ERR] compositor: swapchain init failed on %s: %s\n", name_, strerror(errno));
        drm_close(&dev_);
        return false;
    }

    initialized_ = true;
    in_frame_ = false;
    flip_pending_ = false;
    flip_completed_ = false;
    hw_cursor_ = false;
    pending_cookie_ = 0;
    return true;
}

void DrmOutput::destroy() {
    if (owns_hotplug_fd_ && hotplug_fd_ >= 0) {
        close(hotplug_fd_);
    }
    hotplug_fd_ = -1;
    owns_hotplug_fd_ = false;
    if (initialized_) {
        drm_restore_crtc(&dev_);
        drm_swapchain_destroy(&dev_, &sc_);
        drm_close(&dev_);
        initialized_ = false;
    }
    mgr_ = nullptr;
    in_frame_ = false;
    flip_pending_ = false;
    flip_completed_ = false;
    hw_cursor_ = false;
    pending_cookie_ = 0;
}

void DrmOutput::mark_flip_completed(const struct drm_flip_event &ev) {
    if (!initialized_ || !flip_pending_) {
        return;
    }
    drm_swapchain_complete_flip(&sc_, &ev);
    flip_pending_ = false;
    pending_cookie_ = 0;
    flip_completed_ = true;
}

bool DrmOutput::refresh_mode_from_hotplug() {
    if (!initialized_) {
        return false;
    }
    if (drm_refresh_modes(&dev_) < 0 || dev_.preferred_mode_idx < 0) {
        return false;
    }
    const struct drm_mode_modeinfo *pref = &dev_.modes[dev_.preferred_mode_idx];
    if (drm_modes_equal(pref, &dev_.mode)) {
        return false;
    }
    if (drm_swapchain_resize(&dev_, &sc_, pref, 0x00121c2eu) < 0) {
        return false;
    }
    flip_pending_ = false;
    flip_completed_ = false;
    pending_cookie_ = 0;
    in_frame_ = false;
    return true;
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

void DrmOutput::s_blit_texture_scaled(void *ctx, SurfaceTexture tex, gfx::Rect src_rect,
                                      gfx::Rect dst_rect, const gfx::Rect *clip) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->in_frame_) {
        return;
    }
    struct drm_fb *back = drm_swapchain_back(&self->sc_);
    if (!back || !back->map) {
        return;
    }
    soft_texture_blit_scaled(reinterpret_cast<uint32_t *>(back->map),
                             static_cast<int32_t>(back->width), static_cast<int32_t>(back->height),
                             back->pitch, static_cast<const SoftTexture *>(tex), src_rect, dst_rect,
                             clip);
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
    self->flip_completed_ = false;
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
    if (self->mgr_) {
        self->mgr_->pump_flip_events();
        if (self->flip_completed_) {
            self->flip_completed_ = false;
            return true;
        }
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
    if (self->mgr_) {
        if (!self->mgr_->poll_hotplug(self)) {
            return false;
        }
        return self->refresh_mode_from_hotplug();
    }
    if (drm_poll_hotplug(self->hotplug_fd_) <= 0) {
        return false;
    }
    return self->refresh_mode_from_hotplug();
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

void DrmOutput::s_suspend(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->initialized_) {
        return;
    }
    drm_suspend_crtc(&self->dev_);
    self->in_frame_ = false;
    self->flip_pending_ = false;
    self->flip_completed_ = false;
    self->pending_cookie_ = 0;
    if (!self->dev_.shared_fd) {
        drm_drop_master(self->dev_.fd);
    }
}

bool DrmOutput::s_resume(void *ctx) {
    auto *self = static_cast<DrmOutput *>(ctx);
    if (!self->initialized_) {
        return false;
    }
    if (!self->dev_.shared_fd && drm_set_master(self->dev_.fd) < 0) {
        printf("[ERR] compositor: failed to re-acquire DRM master on %s: %s\n", self->name_,
               strerror(errno));
        return false;
    }
    self->in_frame_ = false;
    self->flip_pending_ = false;
    self->flip_completed_ = false;
    self->pending_cookie_ = 0;
    if (drm_resume_crtc(&self->dev_, &self->sc_) < 0) {
        printf("[ERR] compositor: failed to restore CRTC on %s: %s\n", self->name_,
               strerror(errno));
        return false;
    }
    return true;
}

Output DrmOutput::output() {
    static const OutputBackend ops = {
        &DrmOutput::s_begin_frame,
        &DrmOutput::s_clear,
        &DrmOutput::s_fill_rect,
        &DrmOutput::s_upload_shm,
        &DrmOutput::s_destroy_texture,
        &DrmOutput::s_blit_texture,
        &DrmOutput::s_blit_texture_scaled,
        &DrmOutput::s_draw_cursor,
        &DrmOutput::s_present,
        &DrmOutput::s_handle_page_flip,
        &DrmOutput::s_handle_hotplug,
        &DrmOutput::s_drm_fd,
        &DrmOutput::s_hotplug_fd,
        &DrmOutput::s_info,
        &DrmOutput::s_attach_cursor,
        &DrmOutput::s_detach_cursor,
        &DrmOutput::s_suspend,
        &DrmOutput::s_resume,
        nullptr,
        nullptr,
    };
    return Output(&ops, this);
}

DrmOutputManager::DrmOutputManager() : count_(0), drm_fd_(-1), hotplug_fd_(-1) {
    memset(init_x_, 0, sizeof(init_x_));
    memset(init_y_, 0, sizeof(init_y_));
    for (size_t i = 0; i < DRM_MAX_OUTPUTS; i++) {
        init_scale_120_[i] = 120u;
    }
    memset(hotplug_pending_, 0, sizeof(hotplug_pending_));
}

DrmOutputManager::~DrmOutputManager() {
    destroy();
}

bool DrmOutputManager::init(const char *dev_path, const char *default_mode,
                            const OutputModeSpec *specs, size_t spec_count) {
    destroy();

    const char *path = (dev_path && dev_path[0]) ? dev_path : DRM_DEFAULT_DEVICE;
    struct drm_device devs[DRM_MAX_OUTPUTS];
    size_t found = 0;
    if (drm_open_all(path, devs, DRM_MAX_OUTPUTS, &found) < 0 || found == 0) {
        printf("[ERR] compositor: failed to open %s: %s\n", path, strerror(errno));
        return false;
    }

    drm_fd_ = devs[0].fd;
    hotplug_fd_ = drm_open_hotplug_socket();

    int32_t next_x = 0;
    size_t created = 0;
    for (size_t i = 0; i < found; i++) {
        char cname[32];
        snprintf(cname, sizeof(cname), "%s-%u", drm_connector_type_name(devs[i].connector_type),
                 devs[i].connector_type_id);

        const char *mode_str = nullptr;
        bool has_pos = false;
        int32_t spec_x = 0;
        int32_t spec_y = 0;
        uint32_t scale_120 = 120u;
        for (size_t s = 0; s < spec_count; s++) {
            bool matches = (specs[s].name[0] != '\0') ? (strcmp(specs[s].name, cname) == 0)
                                                      : (i == 0);
            if (!matches) {
                continue;
            }
            if (specs[s].mode_str[0] != '\0') {
                mode_str = specs[s].mode_str;
            }
            if (specs[s].has_pos) {
                has_pos = true;
                spec_x = specs[s].x;
                spec_y = specs[s].y;
            }
            if (specs[s].scale_120 >= 120u) {
                scale_120 = specs[s].scale_120;
            }
        }
        if (!mode_str && i == 0 && default_mode && default_mode[0] != '\0') {
            mode_str = default_mode;
        }

        if (!outputs_[created].init_managed(devs[i], mode_str, this, hotplug_fd_)) {
            /* Clean up any remaining unopened devices cleanly. */
            for (size_t r = i + 1; r < found; r++) {
                drm_close(&devs[r]);
            }
            destroy();
            return false;
        }

        OutputInfo info = outputs_[created].output().info();
        init_scale_120_[created] = scale_120;
        int32_t log_w =
            static_cast<int32_t>((static_cast<int64_t>(info.width) * 120 + scale_120 / 2) /
                                 scale_120);
        if (log_w < 1) {
            log_w = 1;
        }
        if (has_pos) {
            init_x_[created] = spec_x;
            init_y_[created] = spec_y;
        } else {
            init_x_[created] = next_x;
            init_y_[created] = 0;
        }
        int32_t right_edge = init_x_[created] + log_w;
        if (right_edge > next_x) {
            next_x = right_edge;
        }
        created++;
    }

    count_ = created;
    return count_ > 0;
}

void DrmOutputManager::destroy() {
    /* Destroy secondary outputs before primary (which owns drm_fd_). */
    for (size_t i = count_; i > 0; i--) {
        outputs_[i - 1].destroy();
    }
    count_ = 0;
    drm_fd_ = -1;
    if (hotplug_fd_ >= 0) {
        close(hotplug_fd_);
        hotplug_fd_ = -1;
    }
    memset(hotplug_pending_, 0, sizeof(hotplug_pending_));
}

Output DrmOutputManager::output(size_t index) {
    if (index >= count_) {
        return Output();
    }
    return outputs_[index].output();
}

void DrmOutputManager::pump_flip_events() {
    if (drm_fd_ < 0 || count_ == 0) {
        return;
    }
    struct drm_flip_event events[32];
    int n = drm_read_flip_events(drm_fd_, events, 32);
    for (int e = 0; e < n; e++) {
        for (size_t i = 0; i < count_; i++) {
            if (outputs_[i].initialized() &&
                ((events[e].user_data != 0 && events[e].user_data == outputs_[i].pending_cookie()) ||
                 (events[e].crtc_id != 0 && events[e].crtc_id == outputs_[i].crtc_id()))) {
                outputs_[i].mark_flip_completed(events[e]);
                break;
            }
        }
    }
}

bool DrmOutputManager::poll_hotplug(const DrmOutput *out) {
    if (hotplug_fd_ >= 0 && drm_poll_hotplug(hotplug_fd_) > 0) {
        for (size_t i = 0; i < count_; i++) {
            hotplug_pending_[i] = true;
        }
    }
    for (size_t i = 0; i < count_; i++) {
        if (&outputs_[i] == out) {
            if (hotplug_pending_[i]) {
                hotplug_pending_[i] = false;
                return true;
            }
            return false;
        }
    }
    return false;
}

} // namespace comp
