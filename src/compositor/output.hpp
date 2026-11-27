#ifndef WINLINUX_COMPOSITOR_OUTPUT_HPP
#define WINLINUX_COMPOSITOR_OUTPUT_HPP

#include "canvas.hpp"
#include "cursor.hpp"

#include <stddef.h>
#include <stdint.h>

namespace comp {

struct OutputInfo {
    int32_t width;
    int32_t height;
    uint32_t refresh_hz;
    uint32_t mm_width;
    uint32_t mm_height;
    uint64_t flip_count;
    bool hw_cursor;
    char name[32];
};

/* Backend-agnostic output interface (ADR 0012): hides software Canvas vs future GPU GLES2. */
struct OutputBackend {
    bool (*begin_frame)(void *ctx);
    void (*clear)(void *ctx, gfx::Color color);
    void (*fill_rect)(void *ctx, gfx::Rect rect, gfx::Color color);
    void (*draw_cursor)(void *ctx, const gfx::Cursor &cursor);
    bool (*present)(void *ctx, const gfx::Rect *damage, size_t damage_count,
                    bool *out_flip_pending);
    bool (*handle_page_flip)(void *ctx);
    bool (*handle_hotplug)(void *ctx);
    int (*drm_fd)(void *ctx);
    int (*hotplug_fd)(void *ctx);
    OutputInfo (*info)(void *ctx);
    bool (*attach_cursor)(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode);
    void (*detach_cursor)(void *ctx, gfx::Cursor *cursor);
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

    void draw_cursor(const gfx::Cursor &cursor) {
        if (valid() && ops_->draw_cursor) {
            ops_->draw_cursor(ctx_, cursor);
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

  private:
    const OutputBackend *ops_;
    void *ctx_;
};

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

  private:
    static bool s_begin_frame(void *ctx);
    static void s_clear(void *ctx, gfx::Color color);
    static void s_fill_rect(void *ctx, gfx::Rect rect, gfx::Color color);
    static void s_draw_cursor(void *ctx, const gfx::Cursor &cursor);
    static bool s_present(void *ctx, const gfx::Rect *damage, size_t damage_count,
                          bool *out_flip_pending);
    static bool s_handle_page_flip(void *ctx);
    static bool s_handle_hotplug(void *ctx);
    static int s_drm_fd(void *ctx);
    static int s_hotplug_fd(void *ctx);
    static OutputInfo s_info(void *ctx);
    static bool s_attach_cursor(void *ctx, gfx::Cursor *cursor, gfx::CursorMode mode);
    static void s_detach_cursor(void *ctx, gfx::Cursor *cursor);

    uint32_t *front_;
    uint32_t *back_;
    int32_t width_;
    int32_t height_;
    uint32_t refresh_hz_;
    uint64_t flip_count_;
    bool in_frame_;
    char name_[32];
};

} // namespace comp

#endif
