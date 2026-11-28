#include "output.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace comp {

namespace {

constexpr uint32_t div255_round(uint32_t x) {
    return (x + 128u + ((x + 128u) >> 8)) >> 8;
}

/* Porter-Duff source-over of premultiplied ARGB8888 src over dst (0xAARRGGBB). */
inline uint32_t blend_premul_argb(uint32_t dst, uint32_t src) {
    uint32_t sa = (src >> 24) & 0xffu;
    if (sa == 0u) {
        return dst;
    }
    if (sa == 255u) {
        return src;
    }
    uint32_t inv_sa = 255u - sa;
    uint32_t da = (dst >> 24) & 0xffu;
    uint32_t dr = (dst >> 16) & 0xffu;
    uint32_t dg = (dst >> 8) & 0xffu;
    uint32_t db = dst & 0xffu;

    uint32_t sr = (src >> 16) & 0xffu;
    uint32_t sg = (src >> 8) & 0xffu;
    uint32_t sb = src & 0xffu;

    uint32_t out_a = sa + div255_round(da * inv_sa);
    uint32_t out_r = sr + div255_round(dr * inv_sa);
    uint32_t out_g = sg + div255_round(dg * inv_sa);
    uint32_t out_b = sb + div255_round(db * inv_sa);
    if (out_a > 255u) {
        out_a = 255u;
    }
    if (out_r > 255u) {
        out_r = 255u;
    }
    if (out_g > 255u) {
        out_g = 255u;
    }
    if (out_b > 255u) {
        out_b = 255u;
    }
    return (out_a << 24) | (out_r << 16) | (out_g << 8) | out_b;
}

/* Copies copy_rect rows from an SHM pixel buffer into tex (handling unaligned stride/offset). */
void copy_shm_rows(SoftTexture *tex, const void *src_pixels, uint32_t stride_bytes,
                   BufferFormat format, gfx::Rect copy_rect) {
    if (copy_rect.empty()) {
        return;
    }
    const auto *src_base = static_cast<const uint8_t *>(src_pixels);
    int32_t y_end = static_cast<int32_t>(copy_rect.bottom());
    size_t row_bytes = static_cast<size_t>(copy_rect.w) * sizeof(uint32_t);

    if (format == BufferFormat::Argb8888) {
        for (int32_t y = copy_rect.y; y < y_end; y++) {
            const uint8_t *src_row = src_base + static_cast<size_t>(y) * stride_bytes +
                                     static_cast<size_t>(copy_rect.x) * sizeof(uint32_t);
            uint32_t *dst_row = tex->pixels + static_cast<size_t>(y) * static_cast<size_t>(tex->width) +
                                static_cast<size_t>(copy_rect.x);
            memcpy(dst_row, src_row, row_bytes);
        }
        return;
    }

    /* XRGB8888: ignore top 8 bits and normalize to opaque 0xFF. */
    for (int32_t y = copy_rect.y; y < y_end; y++) {
        const uint8_t *src_row = src_base + static_cast<size_t>(y) * stride_bytes +
                                 static_cast<size_t>(copy_rect.x) * sizeof(uint32_t);
        uint32_t *dst_row = tex->pixels + static_cast<size_t>(y) * static_cast<size_t>(tex->width) +
                            static_cast<size_t>(copy_rect.x);
        for (int32_t dx = 0; dx < copy_rect.w; dx++) {
            uint32_t px = 0;
            memcpy(&px, src_row + static_cast<size_t>(dx) * sizeof(uint32_t), sizeof(px));
            dst_row[dx] = px | 0xff000000u;
        }
    }
}

} // namespace

SoftTexture *soft_texture_upload(SoftTexture *existing, const void *src_pixels, int32_t width,
                                 int32_t height, uint32_t stride_bytes, BufferFormat format,
                                 const gfx::Rect *damage) {
    if (!src_pixels || width <= 0 || height <= 0 || width > MAX_SURFACE_DIM ||
        height > MAX_SURFACE_DIM) {
        return nullptr;
    }
    uint64_t pixel_count = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    if (pixel_count == 0 || pixel_count > MAX_SURFACE_PIXELS) {
        return nullptr;
    }
    if (static_cast<uint64_t>(stride_bytes) < static_cast<uint64_t>(width) * sizeof(uint32_t)) {
        return nullptr;
    }

    gfx::Rect full{0, 0, width, height};
    if (existing && existing->pixels && existing->width == width && existing->height == height) {
        gfx::Rect copy_rect = full;
        if (damage && existing->format == format) {
            copy_rect = full.intersect(*damage);
        }
        existing->format = format;
        copy_shm_rows(existing, src_pixels, stride_bytes, format, copy_rect);
        return existing;
    }

    auto *tex = static_cast<SoftTexture *>(calloc(1, sizeof(SoftTexture)));
    if (!tex) {
        return nullptr;
    }
    auto *pixels = static_cast<uint32_t *>(malloc(static_cast<size_t>(pixel_count) * sizeof(uint32_t)));
    if (!pixels) {
        free(tex);
        return nullptr;
    }
    tex->pixels = pixels;
    tex->width = width;
    tex->height = height;
    tex->format = format;
    copy_shm_rows(tex, src_pixels, stride_bytes, format, full);

    soft_texture_destroy(existing);
    return tex;
}

void soft_texture_destroy(SoftTexture *tex) {
    if (!tex) {
        return;
    }
    free(tex->pixels);
    free(tex);
}

void soft_texture_blit(uint32_t *dst_pixels, int32_t dst_w, int32_t dst_h,
                       uint32_t dst_stride_bytes, const SoftTexture *tex, int32_t dst_x,
                       int32_t dst_y, const gfx::Rect *clip) {
    if (!dst_pixels || dst_w <= 0 || dst_h <= 0 || !tex || !tex->pixels || tex->width <= 0 ||
        tex->height <= 0) {
        return;
    }
    if (static_cast<uint64_t>(dst_stride_bytes) < static_cast<uint64_t>(dst_w) * sizeof(uint32_t)) {
        return;
    }

    gfx::Rect clip_rect{0, 0, dst_w, dst_h};
    if (clip) {
        clip_rect = clip_rect.intersect(*clip);
    }
    gfx::Rect area = gfx::Rect{dst_x, dst_y, tex->width, tex->height}.intersect(clip_rect);
    if (area.empty()) {
        return;
    }

    int32_t src_x0 = area.x - dst_x;
    int32_t src_y0 = area.y - dst_y;
    auto *dst_base = reinterpret_cast<uint8_t *>(dst_pixels);

    if (tex->format == BufferFormat::Xrgb8888) {
        size_t row_bytes = static_cast<size_t>(area.w) * sizeof(uint32_t);
        for (int32_t dy = 0; dy < area.h; dy++) {
            const uint32_t *src_row =
                tex->pixels + static_cast<size_t>(src_y0 + dy) * static_cast<size_t>(tex->width) +
                static_cast<size_t>(src_x0);
            auto *dst_row = reinterpret_cast<uint32_t *>(
                dst_base + static_cast<size_t>(area.y + dy) * dst_stride_bytes);
            memcpy(dst_row + area.x, src_row, row_bytes);
        }
        return;
    }

    for (int32_t dy = 0; dy < area.h; dy++) {
        const uint32_t *src_row =
            tex->pixels + static_cast<size_t>(src_y0 + dy) * static_cast<size_t>(tex->width) +
            static_cast<size_t>(src_x0);
        auto *dst_row = reinterpret_cast<uint32_t *>(
            dst_base + static_cast<size_t>(area.y + dy) * dst_stride_bytes);
        uint32_t *dst_span = dst_row + area.x;
        for (int32_t dx = 0; dx < area.w; dx++) {
            dst_span[dx] = blend_premul_argb(dst_span[dx], src_row[dx]);
        }
    }
}

HeadlessOutput::HeadlessOutput()
    : front_(nullptr),
      back_(nullptr),
      width_(0),
      height_(0),
      refresh_hz_(60),
      flip_count_(0),
      frame_filled_pixels_(0),
      frame_blitted_pixels_(0),
      last_filled_pixels_(0),
      last_blitted_pixels_(0),
      last_damage_area_(0),
      last_damage_count_(0),
      in_frame_(false) {
    memset(name_, 0, sizeof(name_));
}

HeadlessOutput::~HeadlessOutput() {
    destroy();
}

bool HeadlessOutput::init(int32_t width, int32_t height, uint32_t refresh_hz, const char *name) {
    destroy();
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        return false;
    }
    size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    uint32_t *f = static_cast<uint32_t *>(calloc(count, sizeof(uint32_t)));
    uint32_t *b = static_cast<uint32_t *>(calloc(count, sizeof(uint32_t)));
    if (!f || !b) {
        free(f);
        free(b);
        return false;
    }
    front_ = f;
    back_ = b;
    width_ = width;
    height_ = height;
    refresh_hz_ = refresh_hz > 0 ? refresh_hz : 60;
    flip_count_ = 0;
    frame_filled_pixels_ = 0;
    frame_blitted_pixels_ = 0;
    last_filled_pixels_ = 0;
    last_blitted_pixels_ = 0;
    last_damage_area_ = 0;
    last_damage_count_ = 0;
    in_frame_ = false;
    snprintf(name_, sizeof(name_), "%s", (name && name[0]) ? name : "HEADLESS-1");
    return true;
}

bool HeadlessOutput::resize(int32_t width, int32_t height, uint32_t refresh_hz) {
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384) {
        return false;
    }
    size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    uint32_t *f = static_cast<uint32_t *>(calloc(count, sizeof(uint32_t)));
    uint32_t *b = static_cast<uint32_t *>(calloc(count, sizeof(uint32_t)));
    if (!f || !b) {
        free(f);
        free(b);
        return false;
    }
    free(front_);
    free(back_);
    front_ = f;
    back_ = b;
    width_ = width;
    height_ = height;
    if (refresh_hz > 0) {
        refresh_hz_ = refresh_hz;
    }
    in_frame_ = false;
    return true;
}

void HeadlessOutput::destroy() {
    free(front_);
    free(back_);
    front_ = nullptr;
    back_ = nullptr;
    width_ = 0;
    height_ = 0;
    in_frame_ = false;
}

bool HeadlessOutput::s_begin_frame(void *ctx) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->back_ || self->width_ <= 0 || self->height_ <= 0) {
        return false;
    }
    self->frame_filled_pixels_ = 0;
    self->frame_blitted_pixels_ = 0;
    self->in_frame_ = true;
    return true;
}

void HeadlessOutput::s_clear(void *ctx, gfx::Color color) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->back_) {
        return;
    }
    gfx::Canvas canvas(self->back_, self->width_, self->height_);
    canvas.clear(color);
    self->frame_filled_pixels_ +=
        static_cast<uint64_t>(self->width_) * static_cast<uint64_t>(self->height_);
}

void HeadlessOutput::s_fill_rect(void *ctx, gfx::Rect rect, gfx::Color color) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->back_) {
        return;
    }
    gfx::Rect vis = rect.intersect(gfx::Rect{0, 0, self->width_, self->height_});
    if (vis.empty()) {
        return;
    }
    gfx::Canvas canvas(self->back_, self->width_, self->height_);
    canvas.fill_rect(vis, color);
    self->frame_filled_pixels_ += static_cast<uint64_t>(vis.w) * static_cast<uint64_t>(vis.h);
}

SurfaceTexture HeadlessOutput::s_upload_shm(void *ctx, SurfaceTexture existing, const void *pixels,
                                            int32_t width, int32_t height, uint32_t stride_bytes,
                                            BufferFormat format, const gfx::Rect *damage) {
    (void)ctx;
    return soft_texture_upload(static_cast<SoftTexture *>(existing), pixels, width, height,
                               stride_bytes, format, damage);
}

void HeadlessOutput::s_destroy_texture(void *ctx, SurfaceTexture tex) {
    (void)ctx;
    soft_texture_destroy(static_cast<SoftTexture *>(tex));
}

void HeadlessOutput::s_blit_texture(void *ctx, SurfaceTexture tex, int32_t dst_x, int32_t dst_y,
                                    const gfx::Rect *clip) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->back_) {
        return;
    }
    const auto *stex = static_cast<const SoftTexture *>(tex);
    if (!stex || !stex->pixels) {
        return;
    }
    gfx::Rect clip_rect{0, 0, self->width_, self->height_};
    if (clip) {
        clip_rect = clip_rect.intersect(*clip);
    }
    gfx::Rect area = gfx::Rect{dst_x, dst_y, stex->width, stex->height}.intersect(clip_rect);
    if (area.empty()) {
        return;
    }
    uint32_t stride = static_cast<uint32_t>(self->width_) * sizeof(uint32_t);
    soft_texture_blit(self->back_, self->width_, self->height_, stride, stex, dst_x, dst_y, &area);
    self->frame_blitted_pixels_ += static_cast<uint64_t>(area.w) * static_cast<uint64_t>(area.h);
}

void HeadlessOutput::s_draw_cursor(void *ctx, const gfx::Cursor &cursor, const gfx::Rect *clip) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->back_) {
        return;
    }
    gfx::Canvas canvas(self->back_, self->width_, self->height_);
    if (clip) {
        canvas.set_clip(*clip);
    }
    cursor.draw_software(canvas);
}

bool HeadlessOutput::s_present(void *ctx, const gfx::Rect *damage, size_t damage_count,
                               bool *out_flip_pending) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->front_ || !self->back_) {
        return false;
    }
    uint64_t dmg_area = 0;
    if (damage) {
        for (size_t i = 0; i < damage_count; i++) {
            if (!damage[i].empty()) {
                dmg_area += static_cast<uint64_t>(damage[i].w) * static_cast<uint64_t>(damage[i].h);
            }
        }
    }
    self->last_filled_pixels_ = self->frame_filled_pixels_;
    self->last_blitted_pixels_ = self->frame_blitted_pixels_;
    self->last_damage_area_ = dmg_area;
    self->last_damage_count_ = damage ? damage_count : 0;
    uint32_t *tmp = self->front_;
    self->front_ = self->back_;
    self->back_ = tmp;
    self->flip_count_++;
    self->in_frame_ = false;
    if (out_flip_pending) {
        *out_flip_pending = false;
    }
    return true;
}

bool HeadlessOutput::s_handle_page_flip(void *ctx) {
    (void)ctx;
    return false;
}

bool HeadlessOutput::s_handle_hotplug(void *ctx) {
    (void)ctx;
    return false;
}

int HeadlessOutput::s_drm_fd(void *ctx) {
    (void)ctx;
    return -1;
}

int HeadlessOutput::s_hotplug_fd(void *ctx) {
    (void)ctx;
    return -1;
}

OutputInfo HeadlessOutput::s_info(void *ctx) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    OutputInfo info{};
    info.width = self->width_;
    info.height = self->height_;
    info.refresh_hz = self->refresh_hz_;
    info.mm_width = 0;
    info.mm_height = 0;
    info.flip_count = self->flip_count_;
    info.hw_cursor = false;
    snprintf(info.name, sizeof(info.name), "%s", self->name_);
    return info;
}

bool HeadlessOutput::s_attach_cursor(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode) {
    (void)ctx;
    if (cursor) {
        cursor->detach_drm();
    }
    return mode != gfx::CursorMode::Hardware;
}

void HeadlessOutput::s_detach_cursor(void *ctx, gfx::Cursor *cursor) {
    (void)ctx;
    if (cursor) {
        cursor->detach_drm();
    }
}

Output HeadlessOutput::output() {
    static const OutputBackend ops = {
        &HeadlessOutput::s_begin_frame,
        &HeadlessOutput::s_clear,
        &HeadlessOutput::s_fill_rect,
        &HeadlessOutput::s_upload_shm,
        &HeadlessOutput::s_destroy_texture,
        &HeadlessOutput::s_blit_texture,
        &HeadlessOutput::s_draw_cursor,
        &HeadlessOutput::s_present,
        &HeadlessOutput::s_handle_page_flip,
        &HeadlessOutput::s_handle_hotplug,
        &HeadlessOutput::s_drm_fd,
        &HeadlessOutput::s_hotplug_fd,
        &HeadlessOutput::s_info,
        &HeadlessOutput::s_attach_cursor,
        &HeadlessOutput::s_detach_cursor,
    };
    return Output(&ops, this);
}

} // namespace comp
