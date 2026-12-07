#ifndef WINLINUX_UI_FONT_MANAGER_HPP
#define WINLINUX_UI_FONT_MANAGER_HPP

#include "base.hpp"
#include "text.hpp"

#include <stdint.h>

namespace ui {

enum class FontRole : uint8_t {
    Regular = 0,
    SemiBold = 1,
    Mono = 2,
};

enum class TextStyle : uint8_t {
    Caption = 0,  /* 12 px */
    Body = 1,     /* 14 px */
    Subtitle = 2, /* 18 px SemiBold */
    Title = 3,    /* 24 px SemiBold */
};

/* Caches loaded FreeType/HarfBuzz gfx::Font instances keyed by role and physical pixel size. */
class FontManager {
  public:
    static constexpr size_t MAX_SLOTS = 24;

    FontManager();
    ~FontManager();

    FontManager(const FontManager &) = delete;
    FontManager &operator=(const FontManager &) = delete;

    /* Returns a cached font at logical_px * text_scale * (scale_120/120) physical pixels. */
    const gfx::Font *get(FontRole role, uint32_t logical_px, uint32_t scale_120 = 120u);

    /* Returns the font for a semantic TextStyle (Caption/Body/Subtitle/Title). */
    const gfx::Font *get_style(TextStyle style, uint32_t scale_120 = 120u);

    /* Global text scale factor (1.0f = 100%, 1.5f = 150%, 2.0f = 200%). */
    void set_text_scale(float scale);
    float text_scale() const { return text_scale_; }

    /* Measures logical dimensions of utf8 using logical_px (taking text_scale into account). */
    gfx::TextMetrics measure(FontRole role, uint32_t logical_px, const char *utf8, size_t len,
                             const gfx::TextOptions &opts = {});
    gfx::TextMetrics measure_style(TextStyle style, const char *utf8,
                                   const gfx::TextOptions &opts = {});

    uint32_t style_logical_px(TextStyle style) const;
    FontRole style_role(TextStyle style) const;

    void clear();

  private:
    struct Slot {
        FontRole role;
        uint32_t phys_px;
        bool loaded;
        uint64_t last_use;
        gfx::Font font;
    };

    const char *resolve_path(FontRole role) const;

    Slot slots_[MAX_SLOTS];
    uint64_t use_tick_;
    float text_scale_;
};

/* Returns the process-wide FontManager instance. */
FontManager &fonts();

} // namespace ui

#endif
