#ifndef WINLINUX_GFX_CURSOR_HPP
#define WINLINUX_GFX_CURSOR_HPP

#include "canvas.hpp"
#include "drm.h"

#include <stdint.h>

namespace gfx {

constexpr int32_t CURSOR_MAX_DIM = 64;

enum class CursorShape : uint8_t {
    Arrow = 0,
    IBeam = 1,
    Crosshair = 2,
};

enum class CursorMode : uint8_t {
    Auto = 0,     /* Prefer DRM hardware cursor plane; fall back seamlessly to software */
    Software = 1, /* Always draw in software onto Canvas */
    Hardware = 2, /* Require DRM hardware cursor plane (fail if unavailable) */
};

/* Straight-alpha ARGB8888 cursor sprite up to 64x64 pixels. */
struct CursorSprite {
    int32_t width;
    int32_t height;
    int32_t hot_x;
    int32_t hot_y;
    uint32_t pixels[CURSOR_MAX_DIM * CURSOR_MAX_DIM];

    bool valid() const {
        return width > 0 && height > 0 && width <= CURSOR_MAX_DIM && height <= CURSOR_MAX_DIM;
    }
};

/* Generates a built-in anti-aliased cursor sprite (Windows 11-inspired arrow, I-beam, crosshair). */
CursorSprite make_cursor_sprite(CursorShape shape);

/* Manages pointer position, shape, and presentation via DRM hardware cursor plane or software. */
class Cursor {
  public:
    explicit Cursor(int32_t screen_w = 1280, int32_t screen_h = 800);
    ~Cursor();

    Cursor(const Cursor &) = delete;
    Cursor &operator=(const Cursor &) = delete;

    /* Attaches to a DRM device according to mode. In Auto mode, falls back to software if HW fails. */
    bool attach_drm(struct drm_device *dev, CursorMode mode = CursorMode::Auto);

    /* Detaches and frees any active hardware cursor resources, reverting to software mode. */
    void detach_drm();

    /* Updates display bounds and clamps the cursor position inside [0..w-1] x [0..h-1]. */
    void set_bounds(int32_t screen_w, int32_t screen_h);

    void set_shape(CursorShape shape);
    void set_sprite(const CursorSprite &sprite);
    void set_visible(bool visible);

    void move_to(int32_t x, int32_t y);
    void move_by(int32_t dx, int32_t dy);

    /* Draws the cursor onto canvas only when visible and NOT presented by a hardware cursor plane. */
    void draw_software(Canvas &canvas) const;

    /* Draws the cursor onto canvas whenever visible (ignoring whether a hardware plane is active). */
    void draw_always(Canvas &canvas) const;

    bool using_hardware() const { return hw_active_; }
    bool visible() const { return visible_; }
    int32_t x() const { return x_; }
    int32_t y() const { return y_; }
    const CursorSprite &sprite() const { return sprite_; }

  private:
    void clamp_position();
    bool upload_hw_sprite();

    CursorSprite sprite_;
    int32_t screen_w_;
    int32_t screen_h_;
    int32_t x_;
    int32_t y_;
    bool visible_;
    struct drm_device *drm_dev_;
    struct drm_cursor hw_cur_;
    bool hw_active_;
};

} // namespace gfx

#endif
