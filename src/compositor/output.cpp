#include "output.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace comp {

HeadlessOutput::HeadlessOutput()
    : front_(nullptr),
      back_(nullptr),
      width_(0),
      height_(0),
      refresh_hz_(60),
      flip_count_(0),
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
}

void HeadlessOutput::s_fill_rect(void *ctx, gfx::Rect rect, gfx::Color color) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->back_) {
        return;
    }
    gfx::Canvas canvas(self->back_, self->width_, self->height_);
    canvas.fill_rect(rect, color);
}

void HeadlessOutput::s_draw_cursor(void *ctx, const gfx::Cursor &cursor) {
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->back_) {
        return;
    }
    gfx::Canvas canvas(self->back_, self->width_, self->height_);
    cursor.draw_software(canvas);
}

bool HeadlessOutput::s_present(void *ctx, const gfx::Rect *damage, size_t damage_count,
                               bool *out_flip_pending) {
    (void)damage;
    (void)damage_count;
    auto *self = static_cast<HeadlessOutput *>(ctx);
    if (!self->in_frame_ || !self->front_ || !self->back_) {
        return false;
    }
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
