#include "icons.hpp"
#include "theme.hpp"
#include "widgets.hpp"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

void test_theme_modes_and_accent() {
    ui::ThemeTokens light = ui::make_theme(ui::ThemeMode::Light);
    ui::ThemeTokens dark = ui::make_theme(ui::ThemeMode::Dark);
    ui::ThemeTokens hc = ui::make_theme(ui::ThemeMode::HighContrast);

    /* Light vs Dark polarity. */
    assert(ui::relative_luminance(light.window_bg) > 0.7f);
    assert(ui::relative_luminance(dark.window_bg) < 0.05f);
    assert(ui::contrast_ratio(light.text_primary, light.window_bg) >= 10.0f);
    assert(ui::contrast_ratio(dark.text_primary, dark.window_bg) >= 10.0f);

    /* High Contrast meets WCAG AAA (>= 7:1) and strengthens borders. */
    assert(ui::contrast_ratio(hc.text_primary, hc.window_bg) >= 18.0f);
    assert(ui::contrast_ratio(hc.text_secondary, hc.window_bg) >= 14.0f);
    assert(ui::contrast_ratio(hc.accent, hc.window_bg) >= 12.0f);
    assert(hc.border_width >= 2);

    /* Custom bright yellow accent picks black text_on_accent; dark navy picks white. */
    ui::ThemeTokens yellow = ui::make_theme(ui::ThemeMode::Light, gfx::Color::rgb(255, 220, 40));
    assert(yellow.text_on_accent.r == 0 && yellow.text_on_accent.g == 0 &&
           yellow.text_on_accent.b == 0);
    ui::ThemeTokens navy = ui::make_theme(ui::ThemeMode::Light, gfx::Color::rgb(16, 40, 120));
    assert(navy.text_on_accent.r == 255 && navy.text_on_accent.g == 255 &&
           navy.text_on_accent.b == 255);

    /* Global theme switching updates active_palette() synchronously. */
    ui::set_theme(ui::ThemeMode::Dark, gfx::Color::rgb(180, 70, 220));
    assert(ui::active_theme_mode() == ui::ThemeMode::Dark);
    assert(ui::active_palette().window_bg.r == dark.window_bg.r);
    assert(ui::active_palette().accent.r == 180 && ui::active_palette().accent.b == 220);

    ui::set_theme(ui::ThemeMode::Light);
    assert(ui::active_theme_mode() == ui::ThemeMode::Light);
    assert(ui::active_palette().window_bg.r == light.window_bg.r);
}

void test_mica_acrylic_and_shadow_rendering() {
    constexpr int32_t W = 200;
    constexpr int32_t H = 140;
    uint32_t *fb = static_cast<uint32_t *>(calloc(W * H, sizeof(uint32_t)));
    assert(fb != nullptr);
    gfx::Canvas canvas(fb, W, H);

    ui::ThemeTokens light = ui::make_theme(ui::ThemeMode::Light);
    ui::draw_mica_backdrop(canvas, canvas.bounds(), light);

    /* Top-left pixel receives subtle accent bloom, differing slightly from bottom-right. */
    uint32_t tl = canvas.get_pixel(2, 2);
    uint32_t br = canvas.get_pixel(W - 3, H - 3);
    assert(tl != br);

    /* Draw a bold red stripe behind an Acrylic panel, then verify blurred translucent blending. */
    canvas.fill_rect(gfx::Rect{40, 20, 120, 100}, gfx::Color::rgb(220, 30, 30));
    gfx::Rect panel{30, 30, 140, 80};
    ui::draw_elevation_shadow(canvas, panel, 8, 3);
    ui::draw_acrylic_surface(canvas, panel, 8, light);

    uint32_t center_px = canvas.get_pixel(100, 70);
    uint8_t cr = static_cast<uint8_t>((center_px >> 16) & 0xffu);
    uint8_t cg = static_cast<uint8_t>((center_px >> 8) & 0xffu);
    /* Red channel must exceed green channel because the red stripe bleeds through Acrylic tint. */
    assert(cr > cg + 15);
    /* Yet Acrylic frosted tint must strongly lighten it compared to raw red (220,30,30). */
    assert(cg > 160);

    free(fb);
}

void test_png_icon_set_and_caching() {
    assert(ui::IconRegistry::builtin_count() >= 40);
    gfx::Color blue = gfx::Color::rgb(0, 103, 192);
    gfx::Color white = gfx::Color::rgb(255, 255, 255);

    for (size_t i = 0; i < ui::IconRegistry::builtin_count(); i++) {
        const char *name = ui::IconRegistry::builtin_name(i);
        assert(name != nullptr);
        const gfx::Image *img = ui::icons().get(name, 20, blue);
        assert(img != nullptr && img->valid());
        assert(img->width() == 20 && img->height() == 20);
        /* Verify icon resampled non-empty opaque/semi-opaque pixels. */
        int lit = 0;
        for (int32_t y = 0; y < img->height(); y++) {
            for (int32_t x = 0; x < img->width(); x++) {
                uint32_t px = img->get_pixel(x, y);
                if (((px >> 24) & 0xffu) > 64u) {
                    lit++;
                }
            }
        }
        assert(lit > 10);
    }

    /* Monochrome UI glyphs are tintable; full-color OS logo and app icons preserve original colors. */
    assert(!ui::icons().is_color_icon("settings"));
    assert(!ui::icons().is_color_icon("home"));
    assert(ui::icons().is_color_icon("brisa-logo"));
    assert(ui::icons().is_color_icon("start")); /* alias -> brisa-logo */
    assert(ui::icons().is_color_icon("app-explorer"));
    assert(ui::icons().is_color_icon("app-terminal"));
    assert(ui::icons().is_color_icon("app-settings"));
    assert(ui::icons().is_color_icon("app-editor"));
    assert(ui::icons().is_color_icon("app-gallery"));
    assert(ui::icons().is_color_icon("app-gfxdemo"));

    /* Tinting a monochrome mask produces exact tint RGB; full-color icons ignore tint RGB. */
    const gfx::Image *mask_blue = ui::icons().get("home", 20, blue);
    assert(mask_blue != nullptr);
    bool checked_mask = false;
    for (int32_t y = 0; y < mask_blue->height(); y++) {
        for (int32_t x = 0; x < mask_blue->width(); x++) {
            uint32_t px = mask_blue->get_pixel(x, y);
            if (((px >> 24) & 0xffu) > 128u) {
                assert(((px >> 16) & 0xffu) == blue.r);
                assert(((px >> 8) & 0xffu) == blue.g);
                assert((px & 0xffu) == blue.b);
                checked_mask = true;
            }
        }
    }
    assert(checked_mask);

    /* Full-color app-explorer (warm amber folder) must not turn pure red when tinted red. */
    gfx::Color red = gfx::Color::rgb(255, 0, 0);
    const gfx::Image *exp_a = ui::icons().get("app-explorer", 24, red);
    const gfx::Image *exp_b = ui::icons().get("app-explorer", 24, blue);
    assert(exp_a != nullptr && exp_a == exp_b); /* RGB tint shares cache slot for color icons */
    bool has_non_red = false;
    for (int32_t y = 0; y < exp_a->height(); y++) {
        for (int32_t x = 0; x < exp_a->width(); x++) {
            uint32_t px = exp_a->get_pixel(x, y);
            if (((px >> 24) & 0xffu) > 200u && ((px >> 8) & 0xffu) > 100u) {
                has_non_red = true;
            }
        }
    }
    assert(has_non_red);

    /* "start" alias shares cache entry with "brisa-logo". */
    const gfx::Image *logo1 = ui::icons().get("brisa-logo", 24, white);
    const gfx::Image *logo2 = ui::icons().get("start", 24, blue);
    assert(logo1 != nullptr && logo1 == logo2);

    /* HiDPI 2x icon resamples cleanly at 40x40 and hits cache on repeat request. */
    const gfx::Image *hi1 = ui::icons().get("settings", 40, white);
    const gfx::Image *hi2 = ui::icons().get("settings", 40, white);
    assert(hi1 != nullptr && hi1 == hi2 && hi1->width() == 40 && hi1->height() == 40);

    /* Path traversal names must be rejected cleanly. */
    assert(ui::icons().get("../etc/passwd", 20, white) == nullptr);
    assert(ui::icons().get("does-not-exist", 20, white) == nullptr);
}

} // namespace

int main() {
    test_theme_modes_and_accent();
    test_mica_acrylic_and_shadow_rendering();
    test_png_icon_set_and_caching();
    printf("[PASS] test_ui_theme\n");
    return 0;
}
