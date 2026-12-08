#ifndef WINLINUX_DESKTOP_WALLPAPER_HPP
#define WINLINUX_DESKTOP_WALLPAPER_HPP

#include "base.hpp"
#include "canvas.hpp"
#include "image.hpp"
#include "theme.hpp"

#include <stdint.h>

namespace desktop {

enum class WallpaperMode : uint8_t {
    Fill = 0,
    Fit = 1,
    Stretch = 2,
    Center = 3,
    Solid = 4,
};

/* Parses fill|fit|stretch|center|solid into WallpaperMode. */
bool parse_wallpaper_mode(const char *s, WallpaperMode *out_mode);

/* Computes source-scaled placement rect for an image of size (img_w, img_h) into (dst_w, dst_h). */
gfx::Rect compute_wallpaper_dst_rect(int32_t img_w, int32_t img_h, int32_t dst_w, int32_t dst_h,
                                     WallpaperMode mode);

/* Loads, scales, caches, and paints PNG/JPEG/SVG or procedural Fluent bloom wallpapers. */
class Wallpaper {
  public:
    Wallpaper();
    ~Wallpaper();

    Wallpaper(const Wallpaper &) = delete;
    Wallpaper &operator=(const Wallpaper &) = delete;

    /* Loads an explicit wallpaper file (PNG, JPEG, or SVG); returns false if unreadable. */
    bool load_file(const char *path);

    /* Switches to the built-in theme wallpaper (winlinux-bloom-{light,dark}.svg or procedural). */
    void use_theme_default(ui::ThemeMode mode);

    void set_mode(WallpaperMode mode);
    WallpaperMode mode() const { return mode_; }
    void set_solid_color(gfx::Color c);
    gfx::Color solid_color() const { return solid_color_; }
    bool has_custom_file() const { return has_custom_file_; }
    const ui::String &path() const { return path_; }

    /* Paints the cached wallpaper onto canvas clipped to dirty_phys. */
    void paint(gfx::Canvas &canvas, gfx::Rect dirty_phys, int32_t phys_w, int32_t phys_h);

    /* Forces cache regeneration on next paint. */
    void invalidate_cache();

  private:
    bool ensure_cache(int32_t phys_w, int32_t phys_h);
    void render_procedural(gfx::Image &dst);
    bool is_svg_path(const char *p) const;

    ui::String path_;
    bool has_custom_file_;
    ui::ThemeMode theme_mode_;
    WallpaperMode mode_;
    gfx::Color solid_color_;

    gfx::Image source_img_; /* Loaded raster source for PNG/JPEG files. */
    gfx::Image cache_img_;  /* Pre-rendered phys_w x phys_h opaque wallpaper buffer. */
    int32_t cache_w_;
    int32_t cache_h_;
    bool cache_valid_;
};

} // namespace desktop

#endif
