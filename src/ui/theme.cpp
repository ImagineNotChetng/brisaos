#include "theme.hpp"

#include "widgets.hpp"

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace ui {

namespace {

bool g_theme_initialized = false;
ThemeTokens g_theme{};
bool g_custom_accent = false;
gfx::Color g_accent = DEFAULT_ACCENT_LIGHT;

uint8_t clamp_u8(int32_t v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

float srgb_channel(uint8_t c) {
    float v = static_cast<float>(c) / 255.0f;
    return (v <= 0.03928f) ? (v / 12.92f) : powf((v + 0.055f) / 1.055f, 2.4f);
}

uint32_t hash_noise(int32_t x, int32_t y) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

void sync_widget_palette(const ThemeTokens &t) {
    WidgetPalette p;
    p.window_bg = t.window_bg;
    p.surface_bg = t.card_bg;
    p.flyout_bg = t.flyout_bg;
    p.ctrl_fill = t.ctrl_fill;
    p.ctrl_hover = t.ctrl_hover;
    p.ctrl_pressed = t.ctrl_pressed;
    p.ctrl_disabled = t.ctrl_disabled;
    p.ctrl_border = t.ctrl_border;
    p.ctrl_border_strong = t.ctrl_border_strong;
    p.accent = t.accent;
    p.accent_hover = t.accent_hover;
    p.accent_pressed = t.accent_pressed;
    p.text_primary = t.text_primary;
    p.text_secondary = t.text_secondary;
    p.text_disabled = t.text_disabled;
    p.text_on_accent = t.text_on_accent;
    p.divider = t.divider;
    p.selection_bg = t.selection_bg;
    p.scrim = t.dialog_scrim;
    p.focus_outer = t.focus_outer;
    p.focus_inner = t.focus_inner;
    p.radius_ctrl = t.radius_control;
    p.radius_overlay = t.radius_overlay;
    p.border_width = t.border_width;
    set_active_palette(p);
}

void ensure_theme_init() {
    if (!g_theme_initialized) {
        g_theme = make_theme(ThemeMode::Light, DEFAULT_ACCENT_LIGHT);
        g_theme_initialized = true;
        sync_widget_palette(g_theme);
    }
}

bool inside_rounded_corner(int32_t x, int32_t y, gfx::Rect r, int32_t rad) {
    if (rad <= 0) {
        return true;
    }
    int32_t lx = x - r.x;
    int32_t ly = y - r.y;
    int32_t dx = 0;
    int32_t dy = 0;
    if (lx < rad) {
        dx = rad - lx - 1;
    } else if (lx >= r.w - rad) {
        dx = lx - (r.w - rad);
    }
    if (ly < rad) {
        dy = rad - ly - 1;
    } else if (ly >= r.h - rad) {
        dy = ly - (r.h - rad);
    }
    if (dx == 0 || dy == 0) {
        return true;
    }
    return dx * dx + dy * dy <= rad * rad;
}

} // namespace

float relative_luminance(gfx::Color c) {
    return 0.2126f * srgb_channel(c.r) + 0.7152f * srgb_channel(c.g) + 0.0722f * srgb_channel(c.b);
}

float contrast_ratio(gfx::Color a, gfx::Color b) {
    float la = relative_luminance(a);
    float lb = relative_luminance(b);
    float hi = la > lb ? la : lb;
    float lo = la > lb ? lb : la;
    return (hi + 0.05f) / (lo + 0.05f);
}

gfx::Color adjust_lightness(gfx::Color c, float delta) {
    float r = static_cast<float>(c.r);
    float g = static_cast<float>(c.g);
    float b = static_cast<float>(c.b);
    if (delta >= 0.0f) {
        r += (255.0f - r) * delta;
        g += (255.0f - g) * delta;
        b += (255.0f - b) * delta;
    } else {
        float scale = 1.0f + delta;
        if (scale < 0.0f) scale = 0.0f;
        r *= scale;
        g *= scale;
        b *= scale;
    }
    return gfx::Color::rgba(clamp_u8(static_cast<int32_t>(r + 0.5f)),
                            clamp_u8(static_cast<int32_t>(g + 0.5f)),
                            clamp_u8(static_cast<int32_t>(b + 0.5f)), c.a);
}

ThemeTokens make_theme(ThemeMode mode) {
    if (mode == ThemeMode::Dark) {
        return make_theme(mode, DEFAULT_ACCENT_DARK);
    }
    if (mode == ThemeMode::HighContrast) {
        return make_theme(mode, DEFAULT_ACCENT_HC);
    }
    return make_theme(mode, DEFAULT_ACCENT_LIGHT);
}

ThemeTokens make_theme(ThemeMode mode, gfx::Color accent) {
    ThemeTokens t{};
    t.mode = mode;
    t.accent = gfx::Color::rgb(accent.r, accent.g, accent.b);

    /* Choose dark or white text on accent based on WCAG contrast ratio. */
    gfx::Color white = gfx::Color::rgb(255, 255, 255);
    gfx::Color black = gfx::Color::rgb(0, 0, 0);
    t.text_on_accent =
        (contrast_ratio(t.accent, white) >= contrast_ratio(t.accent, black)) ? white : black;

    t.radius_control = 4;
    t.radius_card = 8;
    t.radius_overlay = 8;
    t.radius_window = 8;
    t.border_width = 1;
    t.spacing_xs = 4;
    t.spacing_sm = 8;
    t.spacing_md = 12;
    t.spacing_lg = 20;

    if (mode == ThemeMode::Dark) {
        t.window_bg = gfx::Color::rgb(32, 32, 32);              /* #202020 */
        t.mica_base = gfx::Color::rgb(28, 30, 36);              /* #1c1e24 */
        t.mica_tint = gfx::Color::rgba(32, 32, 32, 224);
        t.acrylic_tint = gfx::Color::rgba(44, 44, 44, 214);
        t.layer_bg = gfx::Color::rgb(39, 39, 39);               /* #272727 */
        t.card_bg = gfx::Color::rgb(43, 43, 43);                /* #2b2b2b */
        t.card_bg_secondary = gfx::Color::rgb(50, 50, 50);      /* #323232 */
        t.flyout_bg = gfx::Color::rgb(44, 44, 44);              /* #2c2c2c */
        t.dialog_scrim = gfx::Color::rgba(0, 0, 0, 140);

        t.ctrl_fill = gfx::Color::rgb(53, 53, 53);              /* #353535 */
        t.ctrl_hover = gfx::Color::rgb(62, 62, 62);             /* #3e3e3e */
        t.ctrl_pressed = gfx::Color::rgb(45, 45, 45);           /* #2d2d2d */
        t.ctrl_disabled = gfx::Color::rgb(42, 42, 42);          /* #2a2a2a */
        t.ctrl_input_bg = gfx::Color::rgb(38, 38, 38);
        t.ctrl_border = gfx::Color::rgb(72, 72, 72);
        t.ctrl_border_strong = gfx::Color::rgb(138, 138, 138);
        t.ctrl_border_bottom = gfx::Color::rgb(96, 96, 96);

        t.accent_hover = adjust_lightness(t.accent, -0.08f);
        t.accent_pressed = adjust_lightness(t.accent, -0.18f);
        t.accent_subtle = gfx::Color::rgba(t.accent.r, t.accent.g, t.accent.b, 56);

        t.text_primary = gfx::Color::rgb(255, 255, 255);
        t.text_secondary = gfx::Color::rgb(194, 194, 194);
        t.text_disabled = gfx::Color::rgb(118, 118, 118);
        t.divider = gfx::Color::rgb(61, 61, 61);
        t.selection_bg = gfx::Color::rgba(t.accent.r, t.accent.g, t.accent.b, 64);
        t.focus_outer = gfx::Color::rgb(255, 255, 255);
        t.focus_inner = gfx::Color::rgb(0, 0, 0);
        t.success = gfx::Color::rgb(108, 203, 95);
        t.warning = gfx::Color::rgb(252, 225, 0);
        t.danger = gfx::Color::rgb(255, 153, 164);

        t.titlebar_active_bg = gfx::Color::rgb(32, 38, 52);
        t.titlebar_inactive_bg = gfx::Color::rgb(26, 30, 40);
        t.titlebar_active_text = gfx::Color::rgb(241, 245, 249);
        t.titlebar_inactive_text = gfx::Color::rgb(148, 163, 184);
        t.titlebar_border_active = t.accent;
        t.titlebar_border_inactive = gfx::Color::rgb(60, 68, 86);
        t.titlebar_close_hover = gfx::Color::rgb(196, 43, 28);
    } else if (mode == ThemeMode::HighContrast) {
        /* Windows 11 High Contrast (Night Sky / Aquatic): WCAG AAA (>= 7:1) + strong 2px borders. */
        t.window_bg = gfx::Color::rgb(0, 0, 0);
        t.mica_base = gfx::Color::rgb(0, 0, 0);
        t.mica_tint = gfx::Color::rgb(0, 0, 0);
        t.acrylic_tint = gfx::Color::rgb(0, 0, 0);
        t.layer_bg = gfx::Color::rgb(0, 0, 0);
        t.card_bg = gfx::Color::rgb(0, 0, 0);
        t.card_bg_secondary = gfx::Color::rgb(0, 0, 0);
        t.flyout_bg = gfx::Color::rgb(0, 0, 0);
        t.dialog_scrim = gfx::Color::rgba(0, 0, 0, 200);

        t.ctrl_fill = gfx::Color::rgb(0, 0, 0);
        t.ctrl_hover = gfx::Color::rgb(32, 32, 32);
        t.ctrl_pressed = gfx::Color::rgb(52, 52, 52);
        t.ctrl_disabled = gfx::Color::rgb(0, 0, 0);
        t.ctrl_input_bg = gfx::Color::rgb(0, 0, 0);
        t.ctrl_border = gfx::Color::rgb(255, 255, 255);
        t.ctrl_border_strong = gfx::Color::rgb(255, 255, 255);
        t.ctrl_border_bottom = gfx::Color::rgb(255, 255, 255);

        t.accent = gfx::Color::rgb(26, 235, 255); /* High-luminance cyan (> 14:1 on black) */
        t.accent_hover = gfx::Color::rgb(120, 245, 255);
        t.accent_pressed = gfx::Color::rgb(0, 198, 224);
        t.accent_subtle = gfx::Color::rgba(26, 235, 255, 80);
        t.text_on_accent = gfx::Color::rgb(0, 0, 0);

        t.text_primary = gfx::Color::rgb(255, 255, 255);   /* 21:1 on black */
        t.text_secondary = gfx::Color::rgb(255, 255, 0);   /* 19.5:1 on black */
        t.text_disabled = gfx::Color::rgb(63, 242, 63);    /* 12.6:1 on black */
        t.divider = gfx::Color::rgb(255, 255, 255);
        t.selection_bg = gfx::Color::rgba(26, 235, 255, 110);
        t.focus_outer = gfx::Color::rgb(255, 255, 0);
        t.focus_inner = gfx::Color::rgb(0, 0, 0);
        t.success = gfx::Color::rgb(63, 242, 63);
        t.warning = gfx::Color::rgb(255, 255, 0);
        t.danger = gfx::Color::rgb(255, 102, 102);

        t.titlebar_active_bg = gfx::Color::rgb(0, 0, 0);
        t.titlebar_inactive_bg = gfx::Color::rgb(0, 0, 0);
        t.titlebar_active_text = gfx::Color::rgb(255, 255, 255);
        t.titlebar_inactive_text = gfx::Color::rgb(255, 255, 0);
        t.titlebar_border_active = gfx::Color::rgb(26, 235, 255);
        t.titlebar_border_inactive = gfx::Color::rgb(255, 255, 255);
        t.titlebar_close_hover = gfx::Color::rgb(255, 64, 64);

        t.border_width = 2;
    } else {
        /* Windows 11 Light Mode */
        t.window_bg = gfx::Color::rgb(243, 243, 243);           /* #f3f3f3 */
        t.mica_base = gfx::Color::rgb(236, 241, 248);           /* #ecf1f8 subtle cool wash */
        t.mica_tint = gfx::Color::rgba(243, 243, 243, 218);
        t.acrylic_tint = gfx::Color::rgba(252, 252, 252, 212);
        t.layer_bg = gfx::Color::rgb(249, 249, 249);            /* #f9f9f9 */
        t.card_bg = gfx::Color::rgb(251, 251, 251);             /* #fbfbfb */
        t.card_bg_secondary = gfx::Color::rgb(245, 245, 245);   /* #f5f5f5 */
        t.flyout_bg = gfx::Color::rgb(252, 252, 252);           /* #fcfcfc */
        t.dialog_scrim = gfx::Color::rgba(0, 0, 0, 88);

        t.ctrl_fill = gfx::Color::rgb(255, 255, 255);
        t.ctrl_hover = gfx::Color::rgb(246, 246, 246);
        t.ctrl_pressed = gfx::Color::rgb(237, 237, 237);
        t.ctrl_disabled = gfx::Color::rgb(244, 244, 244);
        t.ctrl_input_bg = gfx::Color::rgb(255, 255, 255);
        t.ctrl_border = gfx::Color::rgb(212, 212, 212);
        t.ctrl_border_strong = gfx::Color::rgb(138, 138, 138);
        t.ctrl_border_bottom = gfx::Color::rgb(184, 184, 184);

        t.accent_hover = adjust_lightness(t.accent, 0.08f);
        t.accent_pressed = adjust_lightness(t.accent, -0.12f);
        t.accent_subtle = gfx::Color::rgba(t.accent.r, t.accent.g, t.accent.b, 42);

        t.text_primary = gfx::Color::rgb(27, 27, 27);           /* #1b1b1b */
        t.text_secondary = gfx::Color::rgb(96, 96, 96);         /* #606060 */
        t.text_disabled = gfx::Color::rgb(156, 156, 156);       /* #9c9c9c */
        t.divider = gfx::Color::rgb(229, 229, 229);             /* #e5e5e5 */
        t.selection_bg = gfx::Color::rgba(t.accent.r, t.accent.g, t.accent.b, 48);
        t.focus_outer = gfx::Color::rgb(27, 27, 27);
        t.focus_inner = gfx::Color::rgb(255, 255, 255);
        t.success = gfx::Color::rgb(15, 123, 15);
        t.warning = gfx::Color::rgb(157, 93, 0);
        t.danger = gfx::Color::rgb(196, 43, 28);

        t.titlebar_active_bg = gfx::Color::rgb(243, 243, 243);
        t.titlebar_inactive_bg = gfx::Color::rgb(235, 235, 235);
        t.titlebar_active_text = gfx::Color::rgb(27, 27, 27);
        t.titlebar_inactive_text = gfx::Color::rgb(112, 112, 112);
        t.titlebar_border_active = t.accent;
        t.titlebar_border_inactive = gfx::Color::rgb(200, 200, 200);
        t.titlebar_close_hover = gfx::Color::rgb(196, 43, 28);
    }

    return t;
}

void draw_mica_backdrop(gfx::Canvas &canvas, gfx::Rect r, const ThemeTokens &t) {
    gfx::Rect vis = r.intersect(canvas.clip()).intersect(canvas.bounds());
    if (vis.empty()) {
        return;
    }
    if (t.mode == ThemeMode::HighContrast) {
        canvas.fill_rect(vis, t.window_bg);
        return;
    }

    /* Soft Mica ambient gradient blending window_bg with subtle accent bloom from top-left. */
    int32_t w = r.w > 1 ? r.w : 1;
    int32_t h = r.h > 1 ? r.h : 1;
    int32_t base_r = t.window_bg.r;
    int32_t base_g = t.window_bg.g;
    int32_t base_b = t.window_bg.b;
    int32_t acc_r = t.accent.r;
    int32_t acc_g = t.accent.g;
    int32_t acc_b = t.accent.b;
    int32_t bloom_strength = (t.mode == ThemeMode::Dark) ? 18 : 14;

    for (int32_t y = vis.y; y < vis.y + vis.h; y++) {
        int32_t fy = ((y - r.y) * 256) / h;
        int32_t vy = 256 - fy;
        for (int32_t x = vis.x; x < vis.x + vis.w; x++) {
            int32_t fx = ((x - r.x) * 256) / w;
            int32_t vx = 256 - fx;
            int32_t weight = ((vx * vy) >> 8) * bloom_strength / 256;
            int32_t rr = base_r + ((acc_r - base_r) * weight) / 256;
            int32_t gg = base_g + ((acc_g - base_g) * weight) / 256;
            int32_t bb = base_b + ((acc_b - base_b) * weight) / 256;
            canvas.put_pixel(x, y, gfx::Color::rgb(clamp_u8(rr), clamp_u8(gg), clamp_u8(bb)));
        }
    }
}

void draw_acrylic_surface(gfx::Canvas &canvas, gfx::Rect r, int32_t radius, const ThemeTokens &t) {
    gfx::Rect vis = r.intersect(canvas.clip()).intersect(canvas.bounds());
    if (vis.empty()) {
        return;
    }
    if (t.mode == ThemeMode::HighContrast) {
        canvas.fill_rounded_rect(r, radius, t.flyout_bg);
        canvas.stroke_rounded_rect(r, radius, t.border_width, t.ctrl_border);
        return;
    }

    int32_t bw = vis.w;
    int32_t bh = vis.h;
    size_t count = static_cast<size_t>(bw) * static_cast<size_t>(bh);
    uint32_t *tmp = static_cast<uint32_t *>(malloc(count * sizeof(uint32_t)));
    if (!tmp) {
        canvas.fill_rounded_rect(r, radius, t.acrylic_tint);
        canvas.stroke_rounded_rect(r, radius, t.border_width, t.ctrl_border);
        return;
    }

    constexpr int32_t R = 4;
    /* Horizontal box blur pass from underlying canvas pixels. */
    for (int32_t y = 0; y < bh; y++) {
        for (int32_t x = 0; x < bw; x++) {
            uint32_t sr = 0, sg = 0, sb = 0, n = 0;
            int32_t x0 = (x - R < 0) ? 0 : (x - R);
            int32_t x1 = (x + R >= bw) ? (bw - 1) : (x + R);
            for (int32_t sx = x0; sx <= x1; sx++) {
                uint32_t px = canvas.get_pixel(vis.x + sx, vis.y + y);
                sr += (px >> 16) & 0xffu;
                sg += (px >> 8) & 0xffu;
                sb += px & 0xffu;
                n++;
            }
            tmp[static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x)] =
                0xff000000u | ((sr / n) << 16) | ((sg / n) << 8) | (sb / n);
        }
    }

    /* Vertical box blur pass + Acrylic tint + subtle deterministic micro-grain. */
    gfx::Color tint = t.acrylic_tint;
    for (int32_t y = 0; y < bh; y++) {
        int32_t y0 = (y - R < 0) ? 0 : (y - R);
        int32_t y1 = (y + R >= bh) ? (bh - 1) : (y + R);
        for (int32_t x = 0; x < bw; x++) {
            if (!inside_rounded_corner(vis.x + x, vis.y + y, r, radius)) {
                continue;
            }
            uint32_t sr = 0, sg = 0, sb = 0, n = 0;
            for (int32_t sy = y0; sy <= y1; sy++) {
                uint32_t px =
                    tmp[static_cast<size_t>(sy) * static_cast<size_t>(bw) + static_cast<size_t>(x)];
                sr += (px >> 16) & 0xffu;
                sg += (px >> 8) & 0xffu;
                sb += px & 0xffu;
                n++;
            }
            uint32_t base = 0xff000000u | ((sr / n) << 16) | ((sg / n) << 8) | (sb / n);
            uint32_t blended = gfx::blend_argb(base, tint);
            int32_t grain = static_cast<int32_t>(hash_noise(vis.x + x, vis.y + y) & 3u) - 1;
            uint8_t cr = clamp_u8(static_cast<int32_t>((blended >> 16) & 0xffu) + grain);
            uint8_t cg = clamp_u8(static_cast<int32_t>((blended >> 8) & 0xffu) + grain);
            uint8_t cb = clamp_u8(static_cast<int32_t>(blended & 0xffu) + grain);
            canvas.put_pixel(vis.x + x, vis.y + y, gfx::Color::rgb(cr, cg, cb));
        }
    }

    free(tmp);
    canvas.stroke_rounded_rect(r, radius, t.border_width, t.ctrl_border);
}

void draw_elevation_shadow(gfx::Canvas &canvas, gfx::Rect r, int32_t radius, int32_t elevation) {
    if (r.empty() || elevation <= 0) {
        return;
    }
    int32_t layers = elevation > 4 ? 4 : elevation;
    for (int32_t i = layers; i >= 1; i--) {
        uint8_t alpha = static_cast<uint8_t>(10 + (layers - i + 1) * 6);
        gfx::Rect sr{r.x - i + 1, r.y + i, r.w + (i - 1) * 2, r.h + i};
        canvas.fill_rounded_rect(sr, radius + i, gfx::Color::rgba(0, 0, 0, alpha));
    }
}

const ThemeTokens &active_theme() {
    ensure_theme_init();
    return g_theme;
}

ThemeMode active_theme_mode() {
    ensure_theme_init();
    return g_theme.mode;
}

void set_theme(ThemeMode mode) {
    ensure_theme_init();
    if (g_custom_accent && mode != ThemeMode::HighContrast) {
        g_theme = make_theme(mode, g_accent);
    } else {
        g_theme = make_theme(mode);
    }
    sync_widget_palette(g_theme);
}

void set_theme(ThemeMode mode, gfx::Color accent) {
    g_custom_accent = true;
    g_accent = accent;
    g_theme = make_theme(mode, accent);
    g_theme_initialized = true;
    sync_widget_palette(g_theme);
}

void set_accent_color(gfx::Color accent) {
    ensure_theme_init();
    g_custom_accent = true;
    g_accent = accent;
    g_theme = make_theme(g_theme.mode, accent);
    sync_widget_palette(g_theme);
}

} // namespace ui
