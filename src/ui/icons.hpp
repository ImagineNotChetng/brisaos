#ifndef BRISA_UI_ICONS_HPP
#define BRISA_UI_ICONS_HPP

#include "base.hpp"
#include "image.hpp"
#include "widget.hpp"

#include <stdint.h>

namespace ui {

/* Loads, resamples, optionally tints (for monochrome masks), and caches BrisaOS PNG icons. */
class IconRegistry {
  public:
    static constexpr size_t MAX_CACHE = 64;

    IconRegistry();
    ~IconRegistry();

    IconRegistry(const IconRegistry &) = delete;
    IconRegistry &operator=(const IconRegistry &) = delete;

    /* Returns a cached PNG icon at phys_size x phys_size, or nullptr if unknown.
     * Monochrome white-mask PNGs are tinted with `tint`; full-color PNGs preserve their colors
     * (modulating only alpha when tint.a < 255). */
    const gfx::Image *get(const char *name, int32_t phys_size, gfx::Color tint);

    /* Draws an icon at logical (x, y) sized to logical_size x logical_size (crisp at any HiDPI). */
    bool draw(PaintContext &ctx, const char *name, int32_t x, int32_t y, int32_t logical_size,
              gfx::Color tint);

    /* Returns true if the named icon is a full-color PNG (not a monochrome tintable mask). */
    bool is_color_icon(const char *name);

    /* Returns the number of shipped built-in icon names available under /usr/share/icons/. */
    static size_t builtin_count();
    static const char *builtin_name(size_t index);

    void clear();

  private:
    struct CacheSlot {
        String name;
        int32_t phys_size;
        uint32_t tint_argb;
        bool is_color;
        bool occupied;
        uint64_t last_use;
        gfx::Image image;
    };

    static const char *resolve_alias(const char *name);
    static bool load_png_source(const char *name, gfx::Image *out_img);
    static bool is_monochrome_mask(const gfx::Image &src);
    static bool resample_icon(const gfx::Image &src, int32_t dst_size, bool is_mask,
                              gfx::Color tint, gfx::Image *out_img);

    CacheSlot cache_[MAX_CACHE];
    uint64_t tick_;
};

IconRegistry &icons();

} // namespace ui

#endif
