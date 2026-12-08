#include "wallpaper.hpp"

#include <math.h>
#include <string.h>
#include <unistd.h>

namespace desktop {

namespace {

bool str_ends_with_ci(const char *s, const char *suffix) {
    if (!s || !suffix) {
        return false;
    }
    size_t slen = strlen(s);
    size_t suflen = strlen(suffix);
    if (slen < suflen) {
        return false;
    }
    const char *p = s + (slen - suflen);
    for (size_t i = 0; i < suflen; i++) {
        char a = p[i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) {
            return false;
        }
    }
    return true;
}

uint8_t clamp_u8(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return static_cast<uint8_t>(v + 0.5f);
}

uint32_t lerp_rgb(gfx::Color a, gfx::Color b, float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    uint8_t r = clamp_u8(static_cast<float>(a.r) + static_cast<float>(b.r - a.r) * t);
    uint8_t g = clamp_u8(static_cast<float>(a.g) + static_cast<float>(b.g - a.g) * t);
    uint8_t bl = clamp_u8(static_cast<float>(a.b) + static_cast<float>(b.b - a.b) * t);
    return 0xff000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | bl;
}

const char *resolve_theme_wallpaper_path(ui::ThemeMode mode) {
    const char *light_paths[] = {
        "/usr/share/wallpapers/winlinux-bloom-light.svg",
        "share/wallpapers/winlinux-bloom-light.svg",
    };
    const char *dark_paths[] = {
        "/usr/share/wallpapers/winlinux-bloom-dark.svg",
        "share/wallpapers/winlinux-bloom-dark.svg",
    };
    const char *const *list = (mode == ui::ThemeMode::Light) ? light_paths : dark_paths;
    for (size_t i = 0; i < 2; i++) {
        if (access(list[i], R_OK) == 0) {
            return list[i];
        }
    }
    return nullptr;
}

} // namespace

bool parse_wallpaper_mode(const char *s, WallpaperMode *out_mode) {
    if (!s || !out_mode) {
        return false;
    }
    if (strcmp(s, "fill") == 0) {
        *out_mode = WallpaperMode::Fill;
        return true;
    }
    if (strcmp(s, "fit") == 0) {
        *out_mode = WallpaperMode::Fit;
        return true;
    }
    if (strcmp(s, "stretch") == 0) {
        *out_mode = WallpaperMode::Stretch;
        return true;
    }
    if (strcmp(s, "center") == 0) {
        *out_mode = WallpaperMode::Center;
        return true;
    }
    if (strcmp(s, "solid") == 0) {
        *out_mode = WallpaperMode::Solid;
        return true;
    }
    return false;
}

gfx::Rect compute_wallpaper_dst_rect(int32_t img_w, int32_t img_h, int32_t dst_w, int32_t dst_h,
                                     WallpaperMode mode) {
    if (img_w <= 0 || img_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return gfx::Rect{0, 0, dst_w > 0 ? dst_w : 0, dst_h > 0 ? dst_h : 0};
    }
    switch (mode) {
    case WallpaperMode::Stretch:
        return gfx::Rect{0, 0, dst_w, dst_h};
    case WallpaperMode::Center:
        return gfx::Rect{(dst_w - img_w) / 2, (dst_h - img_h) / 2, img_w, img_h};
    case WallpaperMode::Fit: {
        double sx = static_cast<double>(dst_w) / static_cast<double>(img_w);
        double sy = static_cast<double>(dst_h) / static_cast<double>(img_h);
        double sc = sx < sy ? sx : sy;
        int32_t w = static_cast<int32_t>(img_w * sc + 0.5);
        int32_t h = static_cast<int32_t>(img_h * sc + 0.5);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        return gfx::Rect{(dst_w - w) / 2, (dst_h - h) / 2, w, h};
    }
    case WallpaperMode::Fill:
    default: {
        double sx = static_cast<double>(dst_w) / static_cast<double>(img_w);
        double sy = static_cast<double>(dst_h) / static_cast<double>(img_h);
        double sc = sx > sy ? sx : sy;
        int32_t w = static_cast<int32_t>(img_w * sc + 0.5);
        int32_t h = static_cast<int32_t>(img_h * sc + 0.5);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        return gfx::Rect{(dst_w - w) / 2, (dst_h - h) / 2, w, h};
    }
    }
}

Wallpaper::Wallpaper()
    : has_custom_file_(false), theme_mode_(ui::ThemeMode::Light), mode_(WallpaperMode::Fill),
      solid_color_(gfx::Color::rgb(16, 36, 72)), cache_w_(0), cache_h_(0), cache_valid_(false) {
    use_theme_default(ui::active_theme_mode());
}

Wallpaper::~Wallpaper() {}

bool Wallpaper::is_svg_path(const char *p) const {
    return str_ends_with_ci(p, ".svg");
}

bool Wallpaper::load_file(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    if (is_svg_path(path)) {
        if (access(path, R_OK) != 0) {
            return false;
        }
        gfx::Image probe;
        if (!probe.load_svg_file(path, 64, 64)) {
            return false;
        }
        source_img_.reset();
        path_ = path;
        has_custom_file_ = true;
        invalidate_cache();
        return true;
    }
    gfx::Image loaded;
    if (!loaded.load_file(path)) {
        return false;
    }
    source_img_ = static_cast<gfx::Image &&>(loaded);
    path_ = path;
    has_custom_file_ = true;
    invalidate_cache();
    return true;
}

void Wallpaper::use_theme_default(ui::ThemeMode mode) {
    theme_mode_ = mode;
    has_custom_file_ = false;
    source_img_.reset();
    path_.clear();
    if (mode == ui::ThemeMode::HighContrast) {
        solid_color_ = gfx::Color::rgb(0, 0, 0);
    } else if (mode == ui::ThemeMode::Dark) {
        solid_color_ = gfx::Color::rgb(9, 20, 40);
    } else {
        solid_color_ = gfx::Color::rgb(212, 232, 252);
    }
    const char *p = (mode == ui::ThemeMode::HighContrast) ? nullptr : resolve_theme_wallpaper_path(mode);
    if (p) {
        path_ = p;
    }
    invalidate_cache();
}

void Wallpaper::set_mode(WallpaperMode mode) {
    if (mode_ != mode) {
        mode_ = mode;
        invalidate_cache();
    }
}

void Wallpaper::set_solid_color(gfx::Color c) {
    solid_color_ = c;
    invalidate_cache();
}

void Wallpaper::invalidate_cache() {
    cache_valid_ = false;
}

void Wallpaper::render_procedural(gfx::Image &dst) {
    int32_t w = dst.width();
    int32_t h = dst.height();
    uint32_t *px = dst.pixels();
    if (!px || w <= 0 || h <= 0) {
        return;
    }
    if (theme_mode_ == ui::ThemeMode::HighContrast) {
        for (int32_t i = 0; i < w * h; i++) {
            px[i] = 0xff000000u;
        }
        return;
    }

    bool dark = (theme_mode_ == ui::ThemeMode::Dark);
    gfx::Color bg_top = dark ? gfx::Color::rgb(8, 18, 36) : gfx::Color::rgb(225, 240, 255);
    gfx::Color bg_bot = dark ? gfx::Color::rgb(13, 29, 58) : gfx::Color::rgb(194, 222, 252);
    gfx::Color bloom_outer = dark ? gfx::Color::rgb(24, 86, 176) : gfx::Color::rgb(46, 134, 235);
    gfx::Color bloom_inner = dark ? gfx::Color::rgb(88, 178, 255) : gfx::Color::rgb(138, 208, 255);

    float inv_w = 1.0f / static_cast<float>(w);
    float inv_h = 1.0f / static_cast<float>(h);

    for (int32_t y = 0; y < h; y++) {
        float ny = static_cast<float>(y) * inv_h;
        uint32_t *row = px + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; x++) {
            float nx = static_cast<float>(x) * inv_w;
            float base_t = 0.55f * ny + 0.45f * nx;
            uint32_t base_px = lerp_rgb(bg_top, bg_bot, base_t);

            float dx1 = (nx - 0.52f) * 1.45f;
            float dy1 = (ny - 0.50f) * 1.65f;
            float d1 = sqrtf(dx1 * dx1 + dy1 * dy1);

            float dx2 = (nx - 0.60f) * 2.1f;
            float dy2 = (ny - 0.44f) * 2.2f;
            float d2 = sqrtf(dx2 * dx2 + dy2 * dy2);

            float a1 = d1 < 0.72f ? (1.0f - d1 / 0.72f) : 0.0f;
            a1 = a1 * a1 * 0.78f;
            float a2 = d2 < 0.48f ? (1.0f - d2 / 0.48f) : 0.0f;
            a2 = a2 * a2 * 0.68f;

            gfx::Color c{static_cast<uint8_t>((base_px >> 16) & 0xffu),
                         static_cast<uint8_t>((base_px >> 8) & 0xffu),
                         static_cast<uint8_t>(base_px & 0xffu), 255u};
            if (a1 > 0.001f) {
                uint32_t m1 = lerp_rgb(c, bloom_outer, a1);
                c.r = static_cast<uint8_t>((m1 >> 16) & 0xffu);
                c.g = static_cast<uint8_t>((m1 >> 8) & 0xffu);
                c.b = static_cast<uint8_t>(m1 & 0xffu);
            }
            if (a2 > 0.001f) {
                uint32_t m2 = lerp_rgb(c, bloom_inner, a2);
                c.r = static_cast<uint8_t>((m2 >> 16) & 0xffu);
                c.g = static_cast<uint8_t>((m2 >> 8) & 0xffu);
                c.b = static_cast<uint8_t>(m2 & 0xffu);
            }
            row[x] = c.to_argb();
        }
    }
}

bool Wallpaper::ensure_cache(int32_t phys_w, int32_t phys_h) {
    if (phys_w <= 0 || phys_h <= 0) {
        return false;
    }
    if (cache_valid_ && cache_img_.valid() && cache_w_ == phys_w && cache_h_ == phys_h) {
        return true;
    }

    if (!cache_img_.allocate(phys_w, phys_h)) {
        return false;
    }
    cache_w_ = phys_w;
    cache_h_ = phys_h;

    gfx::Canvas c(cache_img_.pixels(), phys_w, phys_h, static_cast<uint32_t>(phys_w) * 4u);
    c.clear(solid_color_);

    if (mode_ == WallpaperMode::Solid ||
        (!has_custom_file_ && theme_mode_ == ui::ThemeMode::HighContrast)) {
        cache_valid_ = true;
        return true;
    }

    if (source_img_.valid()) {
        gfx::Rect dst =
            compute_wallpaper_dst_rect(source_img_.width(), source_img_.height(), phys_w, phys_h, mode_);
        gfx::blit_image_scaled(c, dst, source_img_);
        cache_valid_ = true;
        return true;
    }

    if (!path_.empty() && is_svg_path(path_.c_str())) {
        gfx::Image svg;
        int32_t target_w = phys_w;
        int32_t target_h = phys_h;
        if (mode_ == WallpaperMode::Fill || mode_ == WallpaperMode::Fit) {
            /* Rasterize SVG directly into the scaled target box for crisp vectors. */
            gfx::Rect dst = compute_wallpaper_dst_rect(1600, 1000, phys_w, phys_h, mode_);
            target_w = dst.w;
            target_h = dst.h;
            if (svg.load_svg_file(path_.c_str(), target_w, target_h)) {
                gfx::blit_image(c, dst.x, dst.y, svg);
                cache_valid_ = true;
                return true;
            }
        } else if (svg.load_svg_file(path_.c_str(), target_w, target_h)) {
            gfx::Rect dst =
                compute_wallpaper_dst_rect(svg.width(), svg.height(), phys_w, phys_h, mode_);
            gfx::blit_image_scaled(c, dst, svg);
            cache_valid_ = true;
            return true;
        }
    }

    render_procedural(cache_img_);
    cache_valid_ = true;
    return true;
}

void Wallpaper::paint(gfx::Canvas &canvas, gfx::Rect dirty_phys, int32_t phys_w, int32_t phys_h) {
    if (!ensure_cache(phys_w, phys_h)) {
        canvas.fill_rect(dirty_phys.empty() ? canvas.bounds() : dirty_phys, solid_color_);
        return;
    }
    gfx::Rect prev_clip = canvas.clip();
    if (!dirty_phys.empty()) {
        canvas.intersect_clip(dirty_phys);
    }
    gfx::blit_image(canvas, 0, 0, cache_img_);
    canvas.set_clip(prev_clip);
}

} // namespace desktop
