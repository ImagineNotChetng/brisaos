#ifndef WINLINUX_COMPOSITOR_OUTPUT_HPP
#define WINLINUX_COMPOSITOR_OUTPUT_HPP

#include "canvas.hpp"
#include "cursor.hpp"

#include <stddef.h>
#include <stdint.h>

namespace comp {

constexpr int32_t MAX_SURFACE_DIM = 8192;
constexpr uint64_t MAX_SURFACE_PIXELS = 32ull * 1024ull * 1024ull;

enum class BufferFormat : uint8_t {
    Argb8888 = 0, /* Premultiplied ARGB8888 (WL_SHM_FORMAT_ARGB8888) */
    Xrgb8888 = 1, /* Opaque XRGB8888 (WL_SHM_FORMAT_XRGB8888; X byte ignored) */
};

/* Parameters for importing a client dma-buf into a GPU texture (zwp_linux_dmabuf_v1). */
struct DmabufParams {
    int32_t width;
    int32_t height;
    uint32_t format;   /* DRM_FORMAT_* fourcc */
    uint64_t modifier; /* DRM_FORMAT_MOD_* */
    uint32_t flags;
    int plane_count;
    int fds[4];
    uint32_t offsets[4];
    uint32_t strides[4];
};

/* Opaque backend-owned handle for an imported client buffer (SoftTexture or GPU GL texture). */
using SurfaceTexture = void *;

struct OutputInfo {
    int32_t width;
    int32_t height;
    uint32_t refresh_hz;
    uint32_t mm_width;
    uint32_t mm_height;
    uint64_t flip_count;
    bool hw_cursor;
    bool gpu;
    char name[32];
};

/* Backend-agnostic output interface (ADR 0012): hides software Canvas vs future GPU GLES2. */
struct OutputBackend {
    bool (*begin_frame)(void *ctx);
    void (*clear)(void *ctx, gfx::Color color);
    void (*fill_rect)(void *ctx, gfx::Rect rect, gfx::Color color);
    /* Uploads SHM pixels into a backend texture (reusing/replacing existing on success; leaves
     * existing valid on failure). damage == nullptr uploads the full buffer.
     */
    SurfaceTexture (*upload_shm)(void *ctx, SurfaceTexture existing, const void *pixels,
                                 int32_t width, int32_t height, uint32_t stride_bytes,
                                 BufferFormat format, const gfx::Rect *damage);
    void (*destroy_texture)(void *ctx, SurfaceTexture tex);
    void (*blit_texture)(void *ctx, SurfaceTexture tex, int32_t dst_x, int32_t dst_y,
                         const gfx::Rect *clip);
    void (*blit_texture_scaled)(void *ctx, SurfaceTexture tex, gfx::Rect src_rect,
                                gfx::Rect dst_rect, const gfx::Rect *clip);
    void (*draw_cursor)(void *ctx, const gfx::Cursor &cursor, const gfx::Rect *clip);
    bool (*present)(void *ctx, const gfx::Rect *damage, size_t damage_count,
                    bool *out_flip_pending);
    bool (*handle_page_flip)(void *ctx);
    bool (*handle_hotplug)(void *ctx);
    int (*drm_fd)(void *ctx);
    int (*hotplug_fd)(void *ctx);
    OutputInfo (*info)(void *ctx);
    bool (*attach_cursor)(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode);
    void (*detach_cursor)(void *ctx, gfx::Cursor *cursor);
    void (*suspend)(void *ctx);
    bool (*resume)(void *ctx);
    /* Optional GPU-only dma-buf texture import (NULL on software backends). */
    SurfaceTexture (*import_dmabuf)(void *ctx, SurfaceTexture existing, const DmabufParams &params,
                                    BufferFormat *out_format);
    /* Optional query whether driver/surface buffer age requires a full-frame repaint. */
    bool (*needs_full_repaint)(void *ctx);
};

class Output {
  public:
    Output() : ops_(nullptr), ctx_(nullptr) {}
    Output(const OutputBackend *ops, void *ctx) : ops_(ops), ctx_(ctx) {}

    bool valid() const { return ops_ != nullptr && ctx_ != nullptr; }

    bool begin_frame() { return valid() && ops_->begin_frame && ops_->begin_frame(ctx_); }

    void clear(gfx::Color color) {
        if (valid() && ops_->clear) {
            ops_->clear(ctx_, color);
        }
    }

    void fill_rect(gfx::Rect rect, gfx::Color color) {
        if (valid() && ops_->fill_rect) {
            ops_->fill_rect(ctx_, rect, color);
        }
    }

    SurfaceTexture upload_shm(SurfaceTexture existing, const void *pixels, int32_t width,
                              int32_t height, uint32_t stride_bytes, BufferFormat format,
                              const gfx::Rect *damage = nullptr) {
        if (!valid() || !ops_->upload_shm) {
            return nullptr;
        }
        return ops_->upload_shm(ctx_, existing, pixels, width, height, stride_bytes, format,
                                damage);
    }

    void destroy_texture(SurfaceTexture tex) {
        if (valid() && ops_->destroy_texture && tex) {
            ops_->destroy_texture(ctx_, tex);
        }
    }

    void blit_texture(SurfaceTexture tex, int32_t dst_x, int32_t dst_y,
                      const gfx::Rect *clip = nullptr) {
        if (valid() && ops_->blit_texture && tex) {
            ops_->blit_texture(ctx_, tex, dst_x, dst_y, clip);
        }
    }

    void blit_texture_scaled(SurfaceTexture tex, gfx::Rect src_rect, gfx::Rect dst_rect,
                             const gfx::Rect *clip = nullptr) {
        if (!valid() || !tex || src_rect.empty() || dst_rect.empty()) {
            return;
        }
        if (ops_->blit_texture_scaled) {
            ops_->blit_texture_scaled(ctx_, tex, src_rect, dst_rect, clip);
        } else if (ops_->blit_texture) {
            ops_->blit_texture(ctx_, tex, dst_rect.x, dst_rect.y, clip);
        }
    }

    void draw_cursor(const gfx::Cursor &cursor, const gfx::Rect *clip = nullptr) {
        if (valid() && ops_->draw_cursor) {
            ops_->draw_cursor(ctx_, cursor, clip);
        }
    }

    bool present(const gfx::Rect *damage, size_t damage_count, bool *out_flip_pending) {
        if (out_flip_pending) {
            *out_flip_pending = false;
        }
        return valid() && ops_->present &&
               ops_->present(ctx_, damage, damage_count, out_flip_pending);
    }

    bool handle_page_flip() {
        return valid() && ops_->handle_page_flip && ops_->handle_page_flip(ctx_);
    }

    bool handle_hotplug() {
        return valid() && ops_->handle_hotplug && ops_->handle_hotplug(ctx_);
    }

    int drm_fd() const { return (valid() && ops_->drm_fd) ? ops_->drm_fd(ctx_) : -1; }

    int hotplug_fd() const { return (valid() && ops_->hotplug_fd) ? ops_->hotplug_fd(ctx_) : -1; }

    OutputInfo info() const {
        if (valid() && ops_->info) {
            return ops_->info(ctx_);
        }
        OutputInfo empty{};
        return empty;
    }

    bool attach_cursor(gfx::Cursor *cursor, gfx::CursorMode mode) {
        if (!valid() || !ops_->attach_cursor) {
            return mode != gfx::CursorMode::Hardware;
        }
        return ops_->attach_cursor(ctx_, cursor, mode);
    }

    void detach_cursor(gfx::Cursor *cursor) {
        if (valid() && ops_->detach_cursor) {
            ops_->detach_cursor(ctx_, cursor);
        }
    }

    void suspend() {
        if (valid() && ops_->suspend) {
            ops_->suspend(ctx_);
        }
    }

    bool resume() {
        if (!valid() || !ops_->resume) {
            return true;
        }
        return ops_->resume(ctx_);
    }

    bool supports_dmabuf() const { return valid() && ops_->import_dmabuf != nullptr; }

    SurfaceTexture import_dmabuf(SurfaceTexture existing, const DmabufParams &params,
                                 BufferFormat *out_format) {
        if (!valid() || !ops_->import_dmabuf) {
            return nullptr;
        }
        return ops_->import_dmabuf(ctx_, existing, params, out_format);
    }

    bool needs_full_repaint() const {
        return valid() && ops_->needs_full_repaint && ops_->needs_full_repaint(ctx_);
    }

  private:
    const OutputBackend *ops_;
    void *ctx_;
};

/* Shared software texture storage used by HeadlessOutput and DrmOutput. */
struct SoftTexture {
    uint32_t *pixels;
    int32_t width;
    int32_t height;
    BufferFormat format;
};

SoftTexture *soft_texture_upload(SoftTexture *existing, const void *src_pixels, int32_t width,
                                 int32_t height, uint32_t stride_bytes, BufferFormat format,
                                 const gfx::Rect *damage);
void soft_texture_destroy(SoftTexture *tex);
void soft_texture_blit(uint32_t *dst_pixels, int32_t dst_w, int32_t dst_h,
                       uint32_t dst_stride_bytes, const SoftTexture *tex, int32_t dst_x,
                       int32_t dst_y, const gfx::Rect *clip);
void soft_texture_blit_scaled(uint32_t *dst_pixels, int32_t dst_w, int32_t dst_h,
                              uint32_t dst_stride_bytes, const SoftTexture *tex, gfx::Rect src_rect,
                              gfx::Rect dst_rect, const gfx::Rect *clip);

/* Double-buffered in-memory software output for host unit tests (no DRM device required). */
class HeadlessOutput {
  public:
    HeadlessOutput();
    ~HeadlessOutput();

    HeadlessOutput(const HeadlessOutput &) = delete;
    HeadlessOutput &operator=(const HeadlessOutput &) = delete;

    bool init(int32_t width, int32_t height, uint32_t refresh_hz = 60,
              const char *name = "HEADLESS-1");
    bool resize(int32_t width, int32_t height, uint32_t refresh_hz = 60);
    void destroy();

    Output output();

    const uint32_t *front_pixels() const { return front_; }
    int32_t width() const { return width_; }
    int32_t height() const { return height_; }
    uint64_t flip_count() const { return flip_count_; }
    uint64_t last_filled_pixels() const { return last_filled_pixels_; }
    uint64_t last_blitted_pixels() const { return last_blitted_pixels_; }
    uint64_t last_damage_area() const { return last_damage_area_; }
    size_t last_damage_count() const { return last_damage_count_; }
    uint64_t suspend_count() const { return suspend_count_; }
    uint64_t resume_count() const { return resume_count_; }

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

    uint32_t *front_;
    uint32_t *back_;
    int32_t width_;
    int32_t height_;
    uint32_t refresh_hz_;
    uint64_t flip_count_;
    uint64_t frame_filled_pixels_;
    uint64_t frame_blitted_pixels_;
    uint64_t last_filled_pixels_;
    uint64_t last_blitted_pixels_;
    uint64_t last_damage_area_;
    size_t last_damage_count_;
    uint64_t suspend_count_;
    uint64_t resume_count_;
    bool in_frame_;
    char name_[32];
};

} // namespace comp

#endif
