#ifndef WINLINUX_UI_ICONS_HPP
#define WINLINUX_UI_ICONS_HPP

#include "base.hpp"
#include "image.hpp"
#include "widget.hpp"

#include <stdint.h>

namespace ui {

/* Loads, tints, rasterizes (via PlutoSVG), and caches original WinLinux Fluent-style SVG icons. */
class IconRegistry {
  public:
    static constexpr size_t MAX_CACHE = 64;

    IconRegistry();
    ~IconRegistry();

    IconRegistry(const IconRegistry &) = delete;
    IconRegistry &operator=(const IconRegistry &) = delete;

    /* Returns a cached tinted rasterized icon at phys_size x phys_size, or nullptr if unknown. */
    const gfx::Image *get(const char *name, int32_t phys_size, gfx::Color tint);

    /* Draws an icon at logical (x, y) sized to logical_size x logical_size (crisp at any HiDPI). */
    bool draw(PaintContext &ctx, const char *name, int32_t x, int32_t y, int32_t logical_size,
              gfx::Color tint);

    /* Returns the number of built-in icon names available. */
    static size_t builtin_count();
    static const char *builtin_name(size_t index);

    void clear();

  private:
    struct CacheSlot {
        String name;
        int32_t phys_size;
        uint32_t tint_argb;
        bool occupied;
        uint64_t last_use;
        gfx::Image image;
    };

    bool load_svg_source(const char *name, String *out_svg) const;
    static String apply_tint(const String &svg, gfx::Color tint);

    CacheSlot cache_[MAX_CACHE];
    uint64_t tick_;
};

IconRegistry &icons();

} // namespace ui

#endif
