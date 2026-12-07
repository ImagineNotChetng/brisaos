#ifndef WINLINUX_UI_THEME_HPP
#define WINLINUX_UI_THEME_HPP

#include "canvas.hpp"

#include <stddef.h>
#include <stdint.h>

namespace ui {

/* Self-contained theme header (depends only on gfx::Canvas so compositor/shell can reuse it). */

enum class ThemeMode : uint8_t {
    Light = 0,
    Dark = 1,
    HighContrast = 2,
};

constexpr gfx::Color DEFAULT_ACCENT_LIGHT = gfx::Color::rgb(0, 103, 192);       /* #0067c0 */
constexpr gfx::Color DEFAULT_ACCENT_DARK = gfx::Color::rgb(96, 205, 255);       /* #60cdff */
constexpr gfx::Color DEFAULT_ACCENT_HC = gfx::Color::rgb(26, 235, 255);         /* #1aebff */

/* Windows 11 Fluent-inspired design tokens shared by native apps and the desktop shell. */
struct ThemeTokens {
    ThemeMode mode;

    /* Surface layers & materials */
    gfx::Color window_bg;
    gfx::Color mica_base;
    gfx::Color mica_tint;
    gfx::Color acrylic_tint;
    gfx::Color layer_bg;
    gfx::Color card_bg;
    gfx::Color card_bg_secondary;
    gfx::Color flyout_bg;
    gfx::Color dialog_scrim;

    /* Interactive control states */
    gfx::Color ctrl_fill;
    gfx::Color ctrl_hover;
    gfx::Color ctrl_pressed;
    gfx::Color ctrl_disabled;
    gfx::Color ctrl_input_bg;
    gfx::Color ctrl_border;
    gfx::Color ctrl_border_strong;
    gfx::Color ctrl_border_bottom;

    /* Accent palette (derived from accent color) */
    gfx::Color accent;
    gfx::Color accent_hover;
    gfx::Color accent_pressed;
    gfx::Color accent_subtle;
    gfx::Color text_on_accent;

    /* Typography & semantic colors */
    gfx::Color text_primary;
    gfx::Color text_secondary;
    gfx::Color text_disabled;
    gfx::Color divider;
    gfx::Color selection_bg;
    gfx::Color focus_outer;
    gfx::Color focus_inner;
    gfx::Color success;
    gfx::Color warning;
    gfx::Color danger;

    /* Window chrome tokens (reusable by compositor SSD titlebars) */
    gfx::Color titlebar_active_bg;
    gfx::Color titlebar_inactive_bg;
    gfx::Color titlebar_active_text;
    gfx::Color titlebar_inactive_text;
    gfx::Color titlebar_border_active;
    gfx::Color titlebar_border_inactive;
    gfx::Color titlebar_close_hover;

    /* Geometry & spacing tokens (logical px) */
    int32_t radius_control;
    int32_t radius_card;
    int32_t radius_overlay;
    int32_t radius_window;
    int32_t border_width;
    int32_t spacing_xs;
    int32_t spacing_sm;
    int32_t spacing_md;
    int32_t spacing_lg;
};

/* WCAG 2.1 relative luminance [0..1] and contrast ratio [1..21]. */
float relative_luminance(gfx::Color c);
float contrast_ratio(gfx::Color a, gfx::Color b);

/* Adjusts brightness of c by factor (-1.0..+1.0) while preserving alpha. */
gfx::Color adjust_lightness(gfx::Color c, float delta);

/* Builds a complete Windows 11-inspired token set for mode and accent color. */
ThemeTokens make_theme(ThemeMode mode, gfx::Color accent);
ThemeTokens make_theme(ThemeMode mode);

/* Deterministic Mica-like frosted ambient window backdrop rendered onto canvas. */
void draw_mica_backdrop(gfx::Canvas &canvas, gfx::Rect r, const ThemeTokens &t);

/* Deterministic Acrylic-like translucent blurred overlay with subtle noise texture. */
void draw_acrylic_surface(gfx::Canvas &canvas, gfx::Rect r, int32_t radius, const ThemeTokens &t);

/* Soft layered rounded elevation shadow under elevated cards, flyouts, and dialogs. */
void draw_elevation_shadow(gfx::Canvas &canvas, gfx::Rect r, int32_t radius, int32_t elevation);

/* Process-wide theme manager (also keeps WidgetPalette synchronized). */
const ThemeTokens &active_theme();
ThemeMode active_theme_mode();
void set_theme(ThemeMode mode);
void set_theme(ThemeMode mode, gfx::Color accent);
void set_accent_color(gfx::Color accent);

} // namespace ui

#endif
