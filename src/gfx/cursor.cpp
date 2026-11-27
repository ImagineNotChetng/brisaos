#include "cursor.hpp"

#include <math.h>
#include <string.h>

namespace gfx {

namespace {

struct Vec2 {
    float x;
    float y;
};

constexpr float clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

/* Signed distance from point p to a simple polygon (negative inside, positive outside). */
float polygon_sdf(Vec2 p, const Vec2 *verts, int count) {
    float min_d2 = 1e9f;
    bool inside = false;
    for (int i = 0, j = count - 1; i < count; j = i++) {
        Vec2 a = verts[j];
        Vec2 b = verts[i];
        Vec2 e{b.x - a.x, b.y - a.y};
        Vec2 w{p.x - a.x, p.y - a.y};
        float e2 = e.x * e.x + e.y * e.y;
        float t = e2 > 0.0f ? clamp01((w.x * e.x + w.y * e.y) / e2) : 0.0f;
        float dx = w.x - e.x * t;
        float dy = w.y - e.y * t;
        float d2 = dx * dx + dy * dy;
        if (d2 < min_d2) {
            min_d2 = d2;
        }
        bool cond = ((a.y > p.y) != (b.y > p.y)) &&
                    (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x);
        if (cond) {
            inside = !inside;
        }
    }
    float dist = sqrtf(min_d2);
    return inside ? -dist : dist;
}

uint8_t sdf_cov(float d) {
    float cov = clamp01(0.5f - d);
    return static_cast<uint8_t>(cov * 255.0f + 0.5f);
}

/* Generates a clean Windows-11-style pointer arrow (24x24, hotspot at (1,1)). */
CursorSprite make_arrow_sprite() {
    CursorSprite sp;
    memset(&sp, 0, sizeof(sp));
    sp.width = 24;
    sp.height = 24;
    sp.hot_x = 1;
    sp.hot_y = 1;

    /* 7-vertex modern arrow polygon with slight tail stem. */
    static constexpr Vec2 ARROW_VERTS[7] = {
        {1.5f, 1.5f},
        {1.5f, 18.2f},
        {5.6f, 14.4f},
        {8.6f, 20.6f},
        {11.0f, 19.4f},
        {8.0f, 13.4f},
        {13.8f, 13.2f},
    };

    const Color shadow_col = Color::rgba(0, 0, 0, 72);
    const Color border_col = Color::rgb(20, 24, 32);
    const Color fill_col = Color::rgb(255, 255, 255);

    for (int32_t y = 0; y < sp.height; y++) {
        for (int32_t x = 0; x < sp.width; x++) {
            Vec2 p{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
            uint32_t px = 0;

            /* Soft drop shadow offset by (+1.4, +1.8). */
            float d_shadow = polygon_sdf(Vec2{p.x - 1.4f, p.y - 1.8f}, ARROW_VERTS, 7) - 1.1f;
            float shadow_cov = clamp01((1.6f - d_shadow) / 2.8f);
            if (shadow_cov > 0.0f) {
                uint8_t sa = static_cast<uint8_t>(shadow_cov * static_cast<float>(shadow_col.a) +
                                                  0.5f);
                if (sa > 0) {
                    px = Color::rgba(shadow_col.r, shadow_col.g, shadow_col.b, sa).to_argb();
                }
            }

            /* Crisp 1.1px dark outline around the white arrow silhouette. */
            float d = polygon_sdf(p, ARROW_VERTS, 7);
            uint8_t outer_cov = sdf_cov(d - 1.05f);
            if (outer_cov > 0) {
                px = blend_argb(px, Color::rgba(border_col.r, border_col.g, border_col.b, outer_cov));
            }
            uint8_t inner_cov = sdf_cov(d + 0.05f);
            if (inner_cov > 0) {
                px = blend_argb(px, Color::rgba(fill_col.r, fill_col.g, fill_col.b, inner_cov));
            }
            sp.pixels[y * sp.width + x] = px;
        }
    }
    return sp;
}

/* Generates a readable I-beam text cursor (16x22, hotspot at center). */
CursorSprite make_ibeam_sprite() {
    CursorSprite sp;
    memset(&sp, 0, sizeof(sp));
    sp.width = 16;
    sp.height = 22;
    sp.hot_x = 8;
    sp.hot_y = 11;

    Canvas c(sp.pixels, sp.width, sp.height);
    c.clear(Color::rgba(0, 0, 0, 0));

    const Color outline = Color::rgb(255, 255, 255);
    const Color core = Color::rgb(20, 24, 32);

    /* White halo for visibility on dark backgrounds. */
    c.fill_rect(Rect{4, 1, 9, 4}, outline);
    c.fill_rect(Rect{4, 17, 9, 4}, outline);
    c.fill_rect(Rect{6, 3, 5, 16}, outline);
    /* Dark inner I-beam. */
    c.fill_rect(Rect{5, 2, 7, 2}, core);
    c.fill_rect(Rect{5, 18, 7, 2}, core);
    c.fill_rect(Rect{7, 3, 3, 16}, core);
    return sp;
}

/* Generates a centered crosshair cursor (21x21, hotspot at (10,10)). */
CursorSprite make_crosshair_sprite() {
    CursorSprite sp;
    memset(&sp, 0, sizeof(sp));
    sp.width = 21;
    sp.height = 21;
    sp.hot_x = 10;
    sp.hot_y = 10;

    Canvas c(sp.pixels, sp.width, sp.height);
    c.clear(Color::rgba(0, 0, 0, 0));

    const Color outline = Color::rgb(20, 24, 32);
    const Color inner = Color::rgb(255, 255, 255);

    c.fill_rect(Rect{9, 1, 3, 19}, outline);
    c.fill_rect(Rect{1, 9, 19, 3}, outline);
    c.fill_rect(Rect{10, 2, 1, 17}, inner);
    c.fill_rect(Rect{2, 10, 17, 1}, inner);
    return sp;
}

} // namespace

CursorSprite make_cursor_sprite(CursorShape shape) {
    switch (shape) {
    case CursorShape::IBeam:
        return make_ibeam_sprite();
    case CursorShape::Crosshair:
        return make_crosshair_sprite();
    case CursorShape::Arrow:
    default:
        return make_arrow_sprite();
    }
}

Cursor::Cursor(int32_t screen_w, int32_t screen_h)
    : sprite_(make_cursor_sprite(CursorShape::Arrow)),
      screen_w_(screen_w > 0 ? screen_w : 1),
      screen_h_(screen_h > 0 ? screen_h : 1),
      x_(screen_w_ / 2),
      y_(screen_h_ / 2),
      visible_(true),
      drm_dev_(nullptr),
      hw_active_(false) {
    memset(&hw_cur_, 0, sizeof(hw_cur_));
}

Cursor::~Cursor() {
    detach_drm();
}

void Cursor::clamp_position() {
    if (x_ < 0) x_ = 0;
    if (y_ < 0) y_ = 0;
    if (x_ >= screen_w_) x_ = screen_w_ - 1;
    if (y_ >= screen_h_) y_ = screen_h_ - 1;
}

bool Cursor::upload_hw_sprite() {
    if (!drm_dev_ || !sprite_.valid()) {
        return false;
    }
    if (drm_cursor_set_image(drm_dev_, &hw_cur_, sprite_.pixels,
                             static_cast<uint32_t>(sprite_.width),
                             static_cast<uint32_t>(sprite_.height), sprite_.hot_x,
                             sprite_.hot_y) < 0) {
        return false;
    }
    if (visible_) {
        if (drm_cursor_move(drm_dev_, &hw_cur_, x_, y_) < 0) {
            return false;
        }
    } else {
        drm_cursor_hide(drm_dev_, &hw_cur_);
    }
    return true;
}

bool Cursor::attach_drm(struct drm_device *dev, CursorMode mode) {
    detach_drm();
    if (mode == CursorMode::Software) {
        return true;
    }
    if (dev && dev->fd >= 0 && drm_cursor_init(dev, &hw_cur_) == 0) {
        drm_dev_ = dev;
        if (upload_hw_sprite()) {
            hw_active_ = true;
            return true;
        }
        drm_cursor_destroy(dev, &hw_cur_);
        drm_dev_ = nullptr;
    }
    if (mode == CursorMode::Hardware) {
        return false;
    }
    /* Auto mode seamlessly falls back to software rendering. */
    hw_active_ = false;
    return true;
}

void Cursor::detach_drm() {
    if (drm_dev_) {
        drm_cursor_destroy(drm_dev_, &hw_cur_);
        drm_dev_ = nullptr;
    }
    hw_active_ = false;
}

void Cursor::set_bounds(int32_t screen_w, int32_t screen_h) {
    screen_w_ = screen_w > 0 ? screen_w : 1;
    screen_h_ = screen_h > 0 ? screen_h : 1;
    clamp_position();
    if (hw_active_ && visible_) {
        drm_cursor_move(drm_dev_, &hw_cur_, x_, y_);
    }
}

void Cursor::set_shape(CursorShape shape) {
    set_sprite(make_cursor_sprite(shape));
}

void Cursor::set_sprite(const CursorSprite &sprite) {
    if (!sprite.valid()) {
        return;
    }
    sprite_ = sprite;
    if (hw_active_ && !upload_hw_sprite()) {
        detach_drm();
    }
}

void Cursor::set_visible(bool visible) {
    visible_ = visible;
    if (!hw_active_) {
        return;
    }
    if (visible_) {
        if (!upload_hw_sprite()) {
            detach_drm();
        }
    } else {
        drm_cursor_hide(drm_dev_, &hw_cur_);
    }
}

void Cursor::move_to(int32_t x, int32_t y) {
    x_ = x;
    y_ = y;
    clamp_position();
    if (hw_active_ && visible_) {
        drm_cursor_move(drm_dev_, &hw_cur_, x_, y_);
    }
}

void Cursor::move_by(int32_t dx, int32_t dy) {
    int64_t nx = static_cast<int64_t>(x_) + static_cast<int64_t>(dx);
    int64_t ny = static_cast<int64_t>(y_) + static_cast<int64_t>(dy);
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx >= screen_w_) nx = screen_w_ - 1;
    if (ny >= screen_h_) ny = screen_h_ - 1;
    move_to(static_cast<int32_t>(nx), static_cast<int32_t>(ny));
}

void Cursor::draw_software(Canvas &canvas) const {
    if (!visible_ || hw_active_) {
        return;
    }
    draw_always(canvas);
}

void Cursor::draw_always(Canvas &canvas) const {
    if (!visible_ || !sprite_.valid() || canvas.clip().empty()) {
        return;
    }
    int32_t dst_x = x_ - sprite_.hot_x;
    int32_t dst_y = y_ - sprite_.hot_y;
    Rect dst{dst_x, dst_y, sprite_.width, sprite_.height};
    Rect vis = dst.intersect(canvas.clip());
    if (vis.empty()) {
        return;
    }
    int32_t x_end = static_cast<int32_t>(vis.right());
    int32_t y_end = static_cast<int32_t>(vis.bottom());
    for (int32_t py = vis.y; py < y_end; py++) {
        const uint32_t *srow =
            sprite_.pixels + static_cast<size_t>(py - dst_y) * static_cast<size_t>(sprite_.width);
        for (int32_t px = vis.x; px < x_end; px++) {
            uint32_t spx = srow[px - dst_x];
            if (((spx >> 24) & 0xffu) != 0) {
                canvas.put_pixel(px, py, Color::from_argb(spx));
            }
        }
    }
}

} // namespace gfx
