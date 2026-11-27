#include "canvas.hpp"

#include <math.h>
#include <string.h>

namespace gfx {

namespace {

constexpr uint32_t div255_round(uint32_t x) {
    return (x + 128u + ((x + 128u) >> 8)) >> 8;
}

constexpr int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

constexpr float clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

uint8_t coverage_from_sdf(float dist) {
    float cov = clamp01(0.5f - dist);
    return static_cast<uint8_t>(cov * 255.0f + 0.5f);
}

/* Signed distance from point (px, py) to an axis-aligned rounded rectangle (negative inside). */
float rounded_rect_sdf(float px, float py, float cx, float cy, float hx, float hy, float rad) {
    float qx = fabsf(px - cx) - hx;
    float qy = fabsf(py - cy) - hy;
    float ox = qx > 0.0f ? qx : 0.0f;
    float oy = qy > 0.0f ? qy : 0.0f;
    float outside = sqrtf(ox * ox + oy * oy);
    float inside = (qx > qy ? qx : qy);
    if (inside > 0.0f) {
        inside = 0.0f;
    }
    return outside + inside - rad;
}

enum OutCode : uint8_t {
    OUT_INSIDE = 0,
    OUT_LEFT = 1 << 0,
    OUT_RIGHT = 1 << 1,
    OUT_TOP = 1 << 2,
    OUT_BOTTOM = 1 << 3,
};

uint8_t compute_outcode(double x, double y, double xmin, double ymin, double xmax, double ymax) {
    uint8_t code = OUT_INSIDE;
    if (x < xmin) {
        code |= OUT_LEFT;
    } else if (x > xmax) {
        code |= OUT_RIGHT;
    }
    if (y < ymin) {
        code |= OUT_TOP;
    } else if (y > ymax) {
        code |= OUT_BOTTOM;
    }
    return code;
}

/* Cohen-Sutherland line clipping against [xmin, xmax] x [ymin, ymax]. */
bool clip_segment(double &x0, double &y0, double &x1, double &y1, double xmin, double ymin,
                  double xmax, double ymax) {
    uint8_t c0 = compute_outcode(x0, y0, xmin, ymin, xmax, ymax);
    uint8_t c1 = compute_outcode(x1, y1, xmin, ymin, xmax, ymax);
    for (int iter = 0; iter < 16; iter++) {
        if ((c0 | c1) == 0) {
            return true;
        }
        if ((c0 & c1) != 0) {
            return false;
        }
        uint8_t out = c0 ? c0 : c1;
        double x = 0.0;
        double y = 0.0;
        if (out & OUT_TOP) {
            x = x0 + (x1 - x0) * (ymin - y0) / (y1 - y0);
            y = ymin;
        } else if (out & OUT_BOTTOM) {
            x = x0 + (x1 - x0) * (ymax - y0) / (y1 - y0);
            y = ymax;
        } else if (out & OUT_RIGHT) {
            y = y0 + (y1 - y0) * (xmax - x0) / (x1 - x0);
            x = xmax;
        } else {
            y = y0 + (y1 - y0) * (xmin - x0) / (x1 - x0);
            x = xmin;
        }
        if (out == c0) {
            x0 = x;
            y0 = y;
            c0 = compute_outcode(x0, y0, xmin, ymin, xmax, ymax);
        } else {
            x1 = x;
            y1 = y;
            c1 = compute_outcode(x1, y1, xmin, ymin, xmax, ymax);
        }
    }
    return false;
}

} // namespace

Rect Rect::intersect(const Rect &other) const {
    if (empty() || other.empty()) {
        return Rect{0, 0, 0, 0};
    }
    int64_t x0 = x > other.x ? x : other.x;
    int64_t y0 = y > other.y ? y : other.y;
    int64_t x1 = right() < other.right() ? right() : other.right();
    int64_t y1 = bottom() < other.bottom() ? bottom() : other.bottom();
    if (x1 <= x0 || y1 <= y0) {
        return Rect{0, 0, 0, 0};
    }
    return Rect{
        static_cast<int32_t>(x0),
        static_cast<int32_t>(y0),
        static_cast<int32_t>(x1 - x0),
        static_cast<int32_t>(y1 - y0),
    };
}

uint32_t blend_argb(uint32_t dst, Color src) {
    if (src.a == 0) {
        return dst;
    }
    if (src.a == 255) {
        return src.to_argb();
    }

    uint32_t sa = src.a;
    uint32_t inv_sa = 255u - sa;
    uint32_t da = (dst >> 24) & 0xffu;
    uint32_t dr = (dst >> 16) & 0xffu;
    uint32_t dg = (dst >> 8) & 0xffu;
    uint32_t db = dst & 0xffu;

    if (da == 255u) {
        uint32_t r = div255_round(static_cast<uint32_t>(src.r) * sa + dr * inv_sa);
        uint32_t g = div255_round(static_cast<uint32_t>(src.g) * sa + dg * inv_sa);
        uint32_t b = div255_round(static_cast<uint32_t>(src.b) * sa + db * inv_sa);
        return (0xffu << 24) | (r << 16) | (g << 8) | b;
    }

    uint32_t dst_w = div255_round(da * inv_sa);
    uint32_t out_a = sa + dst_w;
    if (out_a == 0) {
        return 0;
    }
    uint32_t half = out_a / 2u;
    uint32_t r = (static_cast<uint32_t>(src.r) * sa + dr * dst_w + half) / out_a;
    uint32_t g = (static_cast<uint32_t>(src.g) * sa + dg * dst_w + half) / out_a;
    uint32_t b = (static_cast<uint32_t>(src.b) * sa + db * dst_w + half) / out_a;
    return (out_a << 24) | (r << 16) | (g << 8) | b;
}

Canvas::Canvas(uint32_t *pixels, int32_t width, int32_t height, uint32_t stride_bytes)
    : pixels_(pixels), width_(0), height_(0), stride_bytes_(0), clip_{0, 0, 0, 0} {
    if (!pixels || width <= 0 || height <= 0) {
        pixels_ = nullptr;
        return;
    }
    uint32_t min_stride = static_cast<uint32_t>(width) * 4u;
    if (stride_bytes == 0) {
        stride_bytes = min_stride;
    }
    if (stride_bytes < min_stride) {
        pixels_ = nullptr;
        return;
    }
    width_ = width;
    height_ = height;
    stride_bytes_ = stride_bytes;
    clip_ = Rect{0, 0, width_, height_};
}

uint32_t *Canvas::row_ptr(int32_t y) {
    uint8_t *base = reinterpret_cast<uint8_t *>(pixels_);
    return reinterpret_cast<uint32_t *>(base + static_cast<size_t>(y) * stride_bytes_);
}

const uint32_t *Canvas::row_ptr(int32_t y) const {
    const uint8_t *base = reinterpret_cast<const uint8_t *>(pixels_);
    return reinterpret_cast<const uint32_t *>(base + static_cast<size_t>(y) * stride_bytes_);
}

void Canvas::set_clip(Rect r) {
    clip_ = bounds().intersect(r);
}

void Canvas::intersect_clip(Rect r) {
    clip_ = clip_.intersect(r);
}

void Canvas::reset_clip() {
    clip_ = bounds();
}

uint32_t Canvas::get_pixel(int32_t x, int32_t y) const {
    if (!pixels_ || x < 0 || y < 0 || x >= width_ || y >= height_) {
        return 0;
    }
    return row_ptr(y)[x];
}

void Canvas::put_pixel(int32_t x, int32_t y, Color c) {
    if (!pixels_ || c.a == 0 || clip_.empty()) {
        return;
    }
    if (x < clip_.x || y < clip_.y || x >= clip_.right() || y >= clip_.bottom()) {
        return;
    }
    uint32_t *dst = &row_ptr(y)[x];
    *dst = blend_argb(*dst, c);
}

void Canvas::blend_pixel_cov(int32_t x, int32_t y, Color c, uint8_t coverage) {
    if (coverage == 0 || c.a == 0) {
        return;
    }
    uint8_t eff_a =
        (coverage == 255) ? c.a : static_cast<uint8_t>(div255_round(static_cast<uint32_t>(c.a) *
                                                                    coverage));
    if (eff_a == 0) {
        return;
    }
    put_pixel(x, y, Color{c.r, c.g, c.b, eff_a});
}

void Canvas::clear(Color c) {
    if (!pixels_) {
        return;
    }
    uint32_t px = c.to_argb();
    for (int32_t y = 0; y < height_; y++) {
        uint32_t *row = row_ptr(y);
        for (int32_t x = 0; x < width_; x++) {
            row[x] = px;
        }
    }
}

void Canvas::fill_rect(Rect r, Color c) {
    if (!pixels_ || c.a == 0) {
        return;
    }
    Rect area = r.intersect(clip_);
    if (area.empty()) {
        return;
    }
    int32_t x_end = static_cast<int32_t>(area.right());
    int32_t y_end = static_cast<int32_t>(area.bottom());
    if (c.a == 255) {
        uint32_t px = c.to_argb();
        for (int32_t y = area.y; y < y_end; y++) {
            uint32_t *row = row_ptr(y);
            for (int32_t x = area.x; x < x_end; x++) {
                row[x] = px;
            }
        }
        return;
    }
    for (int32_t y = area.y; y < y_end; y++) {
        uint32_t *row = row_ptr(y);
        for (int32_t x = area.x; x < x_end; x++) {
            row[x] = blend_argb(row[x], c);
        }
    }
}

void Canvas::stroke_rect(Rect r, int32_t thickness, Color c) {
    if (!pixels_ || r.empty() || thickness <= 0 || c.a == 0) {
        return;
    }
    int32_t min_dim = r.w < r.h ? r.w : r.h;
    if (thickness * 2 >= min_dim) {
        fill_rect(r, c);
        return;
    }
    /* Four disjoint bands so alpha < 255 never double-blends the corners. */
    fill_rect(Rect{r.x, r.y, r.w, thickness}, c);
    fill_rect(Rect{r.x, r.y + r.h - thickness, r.w, thickness}, c);
    fill_rect(Rect{r.x, r.y + thickness, thickness, r.h - 2 * thickness}, c);
    fill_rect(Rect{r.x + r.w - thickness, r.y + thickness, thickness, r.h - 2 * thickness}, c);
}

void Canvas::fill_rounded_rect(Rect r, int32_t radius, Color c) {
    if (!pixels_ || r.empty() || c.a == 0) {
        return;
    }
    int32_t max_r = (r.w < r.h ? r.w : r.h) / 2;
    int32_t rad_i = clamp_i32(radius, 0, max_r);
    if (rad_i == 0) {
        fill_rect(r, c);
        return;
    }

    Rect area = r.intersect(clip_);
    if (area.empty()) {
        return;
    }

    float rad = static_cast<float>(rad_i);
    float cx = static_cast<float>(r.x) + static_cast<float>(r.w) * 0.5f;
    float cy = static_cast<float>(r.y) + static_cast<float>(r.h) * 0.5f;
    float hx = static_cast<float>(r.w) * 0.5f - rad;
    float hy = static_cast<float>(r.h) * 0.5f - rad;

    int32_t left_inner = r.x + rad_i;
    int32_t right_inner = static_cast<int32_t>(r.right()) - rad_i;
    int32_t top_inner = r.y + rad_i;
    int32_t bottom_inner = static_cast<int32_t>(r.bottom()) - rad_i;

    int32_t x_end = static_cast<int32_t>(area.right());
    int32_t y_end = static_cast<int32_t>(area.bottom());

    for (int32_t y = area.y; y < y_end; y++) {
        uint32_t *row = row_ptr(y);
        bool in_corner_y = (y < top_inner || y >= bottom_inner);
        if (!in_corner_y) {
            if (c.a == 255) {
                uint32_t px = c.to_argb();
                for (int32_t x = area.x; x < x_end; x++) {
                    row[x] = px;
                }
            } else {
                for (int32_t x = area.x; x < x_end; x++) {
                    row[x] = blend_argb(row[x], c);
                }
            }
            continue;
        }
        float py = static_cast<float>(y) + 0.5f;
        for (int32_t x = area.x; x < x_end; x++) {
            if (x >= left_inner && x < right_inner) {
                row[x] = blend_argb(row[x], c);
                continue;
            }
            float px = static_cast<float>(x) + 0.5f;
            float d = rounded_rect_sdf(px, py, cx, cy, hx, hy, rad);
            uint8_t cov = coverage_from_sdf(d);
            if (cov == 255) {
                row[x] = blend_argb(row[x], c);
            } else if (cov > 0) {
                uint8_t eff_a = static_cast<uint8_t>(div255_round(static_cast<uint32_t>(c.a) *
                                                                  cov));
                row[x] = blend_argb(row[x], Color{c.r, c.g, c.b, eff_a});
            }
        }
    }
}

void Canvas::stroke_rounded_rect(Rect r, int32_t radius, int32_t thickness, Color c) {
    if (!pixels_ || r.empty() || thickness <= 0 || c.a == 0) {
        return;
    }
    int32_t min_dim = r.w < r.h ? r.w : r.h;
    int32_t max_r = min_dim / 2;
    int32_t rad_i = clamp_i32(radius, 0, max_r);
    if (thickness * 2 >= min_dim) {
        fill_rounded_rect(r, rad_i, c);
        return;
    }
    if (rad_i == 0) {
        stroke_rect(r, thickness, c);
        return;
    }

    Rect area = r.intersect(clip_);
    if (area.empty()) {
        return;
    }

    float rad = static_cast<float>(rad_i);
    float cx = static_cast<float>(r.x) + static_cast<float>(r.w) * 0.5f;
    float cy = static_cast<float>(r.y) + static_cast<float>(r.h) * 0.5f;
    float hx = static_cast<float>(r.w) * 0.5f - rad;
    float hy = static_cast<float>(r.h) * 0.5f - rad;

    float in_w = static_cast<float>(r.w - 2 * thickness);
    float in_h = static_cast<float>(r.h - 2 * thickness);
    float in_rad = static_cast<float>(rad_i > thickness ? rad_i - thickness : 0);
    float in_hx = in_w * 0.5f - in_rad;
    float in_hy = in_h * 0.5f - in_rad;

    int32_t hole_x0 = r.x + thickness + (rad_i > thickness ? rad_i - thickness : 0);
    int32_t hole_x1 =
        static_cast<int32_t>(r.right()) - thickness - (rad_i > thickness ? rad_i - thickness : 0);
    int32_t hole_y0 = r.y + thickness + (rad_i > thickness ? rad_i - thickness : 0);
    int32_t hole_y1 =
        static_cast<int32_t>(r.bottom()) - thickness - (rad_i > thickness ? rad_i - thickness : 0);

    int32_t x_end = static_cast<int32_t>(area.right());
    int32_t y_end = static_cast<int32_t>(area.bottom());

    for (int32_t y = area.y; y < y_end; y++) {
        uint32_t *row = row_ptr(y);
        float py = static_cast<float>(y) + 0.5f;
        bool in_hole_y = (y >= hole_y0 && y < hole_y1);
        for (int32_t x = area.x; x < x_end; x++) {
            if (in_hole_y && x >= hole_x0 && x < hole_x1) {
                continue;
            }
            float px = static_cast<float>(x) + 0.5f;
            float d_out = rounded_rect_sdf(px, py, cx, cy, hx, hy, rad);
            float d_in = rounded_rect_sdf(px, py, cx, cy, in_hx, in_hy, in_rad);
            float d_band = d_out > -d_in ? d_out : -d_in;
            uint8_t cov = coverage_from_sdf(d_band);
            if (cov == 255) {
                row[x] = blend_argb(row[x], c);
            } else if (cov > 0) {
                uint8_t eff_a = static_cast<uint8_t>(div255_round(static_cast<uint32_t>(c.a) *
                                                                  cov));
                row[x] = blend_argb(row[x], Color{c.r, c.g, c.b, eff_a});
            }
        }
    }
}

void Canvas::draw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, Color c) {
    if (!pixels_ || c.a == 0 || clip_.empty()) {
        return;
    }
    if (x0 == x1 && y0 == y1) {
        put_pixel(x0, y0, c);
        return;
    }

    double cx0 = static_cast<double>(x0);
    double cy0 = static_cast<double>(y0);
    double cx1 = static_cast<double>(x1);
    double cy1 = static_cast<double>(y1);
    /* Pre-clip with a 1-pixel margin so Bresenham steps stay bounded even for huge inputs. */
    if (!clip_segment(cx0, cy0, cx1, cy1, static_cast<double>(clip_.x) - 1.0,
                      static_cast<double>(clip_.y) - 1.0,
                      static_cast<double>(clip_.right()),
                      static_cast<double>(clip_.bottom()))) {
        return;
    }

    /* Use original integer endpoints when already inside a reasonable window for exact stepping. */
    int64_t ix0 = x0, iy0 = y0, ix1 = x1, iy1 = y1;
    int64_t margin = 4096;
    if (ix0 < clip_.x - margin || ix0 > clip_.right() + margin || iy0 < clip_.y - margin ||
        iy0 > clip_.bottom() + margin || ix1 < clip_.x - margin || ix1 > clip_.right() + margin ||
        iy1 < clip_.y - margin || iy1 > clip_.bottom() + margin) {
        ix0 = static_cast<int64_t>(llround(cx0));
        iy0 = static_cast<int64_t>(llround(cy0));
        ix1 = static_cast<int64_t>(llround(cx1));
        iy1 = static_cast<int64_t>(llround(cy1));
    }

    int64_t dx = ix1 >= ix0 ? (ix1 - ix0) : (ix0 - ix1);
    int64_t dy = iy1 >= iy0 ? (iy1 - iy0) : (iy0 - iy1);
    int64_t sx = ix0 < ix1 ? 1 : -1;
    int64_t sy = iy0 < iy1 ? 1 : -1;
    int64_t err = dx - dy;

    while (true) {
        if (ix0 >= clip_.x && ix0 < clip_.right() && iy0 >= clip_.y && iy0 < clip_.bottom()) {
            uint32_t *dst = &row_ptr(static_cast<int32_t>(iy0))[static_cast<int32_t>(ix0)];
            *dst = blend_argb(*dst, c);
        }
        if (ix0 == ix1 && iy0 == iy1) {
            break;
        }
        int64_t e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            ix0 += sx;
        }
        if (e2 < dx) {
            err += dx;
            iy0 += sy;
        }
    }
}

void Canvas::draw_line_aa(int32_t x0, int32_t y0, int32_t x1, int32_t y1, Color c) {
    if (!pixels_ || c.a == 0 || clip_.empty()) {
        return;
    }
    if (x0 == x1 || y0 == y1) {
        draw_line(x0, y0, x1, y1, c);
        return;
    }

    double fx0 = static_cast<double>(x0);
    double fy0 = static_cast<double>(y0);
    double fx1 = static_cast<double>(x1);
    double fy1 = static_cast<double>(y1);
    if (!clip_segment(fx0, fy0, fx1, fy1, static_cast<double>(clip_.x) - 2.0,
                      static_cast<double>(clip_.y) - 2.0,
                      static_cast<double>(clip_.right()) + 1.0,
                      static_cast<double>(clip_.bottom()) + 1.0)) {
        return;
    }

    bool steep = fabs(fy1 - fy0) > fabs(fx1 - fx0);
    if (steep) {
        double t = fx0;
        fx0 = fy0;
        fy0 = t;
        t = fx1;
        fx1 = fy1;
        fy1 = t;
    }
    if (fx0 > fx1) {
        double t = fx0;
        fx0 = fx1;
        fx1 = t;
        t = fy0;
        fy0 = fy1;
        fy1 = t;
    }

    double dx = fx1 - fx0;
    double dy = fy1 - fy0;
    double gradient = dx == 0.0 ? 1.0 : dy / dx;

    int32_t xstart = static_cast<int32_t>(floor(fx0 + 0.5));
    int32_t xend = static_cast<int32_t>(floor(fx1 + 0.5));
    double intery = fy0 + gradient * (static_cast<double>(xstart) - fx0);

    for (int32_t x = xstart; x <= xend; x++) {
        int32_t iy = static_cast<int32_t>(floor(intery));
        double frac = intery - static_cast<double>(iy);
        uint8_t cov0 = static_cast<uint8_t>((1.0 - frac) * 255.0 + 0.5);
        uint8_t cov1 = static_cast<uint8_t>(frac * 255.0 + 0.5);
        if (steep) {
            blend_pixel_cov(iy, x, c, cov0);
            blend_pixel_cov(iy + 1, x, c, cov1);
        } else {
            blend_pixel_cov(x, iy, c, cov0);
            blend_pixel_cov(x, iy + 1, c, cov1);
        }
        intery += gradient;
    }
}

void Canvas::draw_line_thick(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t thickness,
                             Color c) {
    if (!pixels_ || c.a == 0 || thickness <= 0 || clip_.empty()) {
        return;
    }
    if (thickness == 1) {
        draw_line(x0, y0, x1, y1, c);
        return;
    }

    float rad = static_cast<float>(thickness) * 0.5f;
    int32_t pad = thickness / 2 + 2;
    int64_t min_x = (x0 < x1 ? x0 : x1) - static_cast<int64_t>(pad);
    int64_t max_x = (x0 > x1 ? x0 : x1) + static_cast<int64_t>(pad);
    int64_t min_y = (y0 < y1 ? y0 : y1) - static_cast<int64_t>(pad);
    int64_t max_y = (y0 > y1 ? y0 : y1) + static_cast<int64_t>(pad);

    if (min_x < clip_.x) {
        min_x = clip_.x;
    }
    if (min_y < clip_.y) {
        min_y = clip_.y;
    }
    if (max_x > clip_.right()) {
        max_x = clip_.right();
    }
    if (max_y > clip_.bottom()) {
        max_y = clip_.bottom();
    }
    if (min_x >= max_x || min_y >= max_y) {
        return;
    }

    float ax = static_cast<float>(x0) + 0.5f;
    float ay = static_cast<float>(y0) + 0.5f;
    float bx = static_cast<float>(x1) + 0.5f;
    float by = static_cast<float>(y1) + 0.5f;
    float vx = bx - ax;
    float vy = by - ay;
    float len2 = vx * vx + vy * vy;

    for (int32_t y = static_cast<int32_t>(min_y); y < static_cast<int32_t>(max_y); y++) {
        uint32_t *row = row_ptr(y);
        float py = static_cast<float>(y) + 0.5f;
        for (int32_t x = static_cast<int32_t>(min_x); x < static_cast<int32_t>(max_x); x++) {
            float px = static_cast<float>(x) + 0.5f;
            float t = 0.0f;
            if (len2 > 0.0f) {
                t = ((px - ax) * vx + (py - ay) * vy) / len2;
                t = clamp01(t);
            }
            float dx = px - (ax + t * vx);
            float dy = py - (ay + t * vy);
            float dist = sqrtf(dx * dx + dy * dy) - rad;
            uint8_t cov = coverage_from_sdf(dist);
            if (cov == 255) {
                row[x] = blend_argb(row[x], c);
            } else if (cov > 0) {
                uint8_t eff_a = static_cast<uint8_t>(div255_round(static_cast<uint32_t>(c.a) *
                                                                  cov));
                row[x] = blend_argb(row[x], Color{c.r, c.g, c.b, eff_a});
            }
        }
    }
}

} // namespace gfx
