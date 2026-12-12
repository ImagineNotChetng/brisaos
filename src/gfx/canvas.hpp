#ifndef BRISA_GFX_CANVAS_HPP
#define BRISA_GFX_CANVAS_HPP

#include <stddef.h>
#include <stdint.h>

namespace gfx {

struct Color {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;

    static constexpr Color rgb(uint8_t red, uint8_t green, uint8_t blue) {
        return Color{red, green, blue, 255};
    }

    static constexpr Color rgba(uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha) {
        return Color{red, green, blue, alpha};
    }

    static constexpr Color from_argb(uint32_t argb) {
        return Color{
            static_cast<uint8_t>((argb >> 16) & 0xffu),
            static_cast<uint8_t>((argb >> 8) & 0xffu),
            static_cast<uint8_t>(argb & 0xffu),
            static_cast<uint8_t>((argb >> 24) & 0xffu),
        };
    }

    constexpr uint32_t to_argb() const {
        return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) |
               (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
    }

    constexpr uint32_t to_xrgb() const {
        return (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) |
               static_cast<uint32_t>(b);
    }
};

struct Rect {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;

    constexpr bool empty() const { return w <= 0 || h <= 0; }

    constexpr int64_t right() const {
        return static_cast<int64_t>(x) + static_cast<int64_t>(w);
    }

    constexpr int64_t bottom() const {
        return static_cast<int64_t>(y) + static_cast<int64_t>(h);
    }

    Rect intersect(const Rect &other) const;
};

/* Porter-Duff source-over blend of straight-alpha src over dst (0xAARRGGBB). */
uint32_t blend_argb(uint32_t dst, Color src);

class Canvas {
  public:
    /* Wraps a caller-owned ARGB8888/XRGB8888 pixel buffer. stride_bytes == 0 means width * 4. */
    Canvas(uint32_t *pixels, int32_t width, int32_t height, uint32_t stride_bytes = 0);

    int32_t width() const { return width_; }
    int32_t height() const { return height_; }
    uint32_t stride_bytes() const { return stride_bytes_; }
    uint32_t *pixels() { return pixels_; }
    const uint32_t *pixels() const { return pixels_; }
    Rect bounds() const { return Rect{0, 0, width_, height_}; }
    Rect clip() const { return clip_; }

    void set_clip(Rect r);
    void intersect_clip(Rect r);
    void reset_clip();

    uint32_t get_pixel(int32_t x, int32_t y) const;
    void put_pixel(int32_t x, int32_t y, Color c);
    void blend_pixel_cov(int32_t x, int32_t y, Color c, uint8_t coverage);

    /* Overwrites the entire buffer with c (ignoring the active clip rectangle). */
    void clear(Color c);

    /* Draws a filled axis-aligned rectangle (clipped and alpha-blended). */
    void fill_rect(Rect r, Color c);

    /* Draws an inset rectangle outline without double-blending corners. */
    void stroke_rect(Rect r, int32_t thickness, Color c);

    /* Draws a filled rounded rectangle with anti-aliased corners. */
    void fill_rounded_rect(Rect r, int32_t radius, Color c);

    /* Draws an anti-aliased inset rounded rectangle border in a single pass. */
    void stroke_rounded_rect(Rect r, int32_t radius, int32_t thickness, Color c);

    /* Draws a crisp 1-pixel Bresenham line clipped to the active clip rectangle. */
    void draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, Color c);

    /* Draws an anti-aliased 1-pixel Xiaolin Wu line clipped to the active clip rectangle. */
    void draw_line_aa(int32_t x0, int32_t y0, int32_t x1, int32_t y1, Color c);

    /* Draws an anti-aliased thick line with rounded end caps (single pass, no self-overdraw). */
    void draw_line_thick(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t thickness,
                         Color c);

  private:
    uint32_t *row_ptr(int32_t y);
    const uint32_t *row_ptr(int32_t y) const;

    uint32_t *pixels_;
    int32_t width_;
    int32_t height_;
    uint32_t stride_bytes_;
    Rect clip_;
};

} // namespace gfx

#endif
