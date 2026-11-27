#include "text.hpp"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static constexpr int32_t SCENE_W = 240;
static constexpr int32_t SCENE_H = 120;

static bool write_ppm_p3(const char *path, const uint32_t *pixels, int32_t w, int32_t h) {
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    fprintf(f, "P3\n%d %d\n255\n", w, h);
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            uint32_t px = pixels[y * w + x];
            fprintf(f, "%u %u %u%c", (px >> 16) & 0xffu, (px >> 8) & 0xffu, px & 0xffu,
                    (x + 1 == w) ? '\n' : ' ');
        }
    }
    return fclose(f) == 0;
}

static bool compare_with_ref_ppm(const char *path, const uint32_t *pixels, int32_t w, int32_t h) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[FAIL] missing reference image: %s\n", path);
        return false;
    }
    char magic[8] = {0};
    int rw = 0, rh = 0, maxv = 0;
    if (fscanf(f, "%7s %d %d %d", magic, &rw, &rh, &maxv) != 4 || strcmp(magic, "P3") != 0 ||
        rw != w || rh != h || maxv != 255) {
        fprintf(stderr, "[FAIL] invalid PPM header in %s\n", path);
        fclose(f);
        return false;
    }
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            unsigned r = 0, g = 0, b = 0;
            if (fscanf(f, "%u %u %u", &r, &g, &b) != 3) {
                fprintf(stderr, "[FAIL] truncated pixel data in %s at (%d,%d)\n", path, x, y);
                fclose(f);
                return false;
            }
            uint32_t got = pixels[y * w + x] & 0x00ffffffu;
            uint32_t exp = ((r & 0xffu) << 16) | ((g & 0xffu) << 8) | (b & 0xffu);
            if (got != exp) {
                fprintf(stderr, "[FAIL] %s mismatch at (%d,%d): expected #%06x, got #%06x\n", path,
                        x, y, exp, got);
                fclose(f);
                return false;
            }
        }
    }
    fclose(f);
    return true;
}

static void find_ink_bounds(const uint32_t *buf, int32_t w, int32_t h, uint32_t bg_rgb,
                            int32_t *min_x, int32_t *max_x, int32_t *min_y, int32_t *max_y) {
    int32_t x0 = w, x1 = -1, y0 = h, y1 = -1;
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            if ((buf[y * w + x] & 0x00ffffffu) != bg_rgb) {
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
        }
    }
    *min_x = x0;
    *max_x = x1;
    *min_y = y0;
    *max_y = y1;
}

static void test_utf8_decode(void) {
    uint32_t cp = 0;
    assert(gfx::utf8_decode("A", 1, &cp) == 1 && cp == 'A');
    assert(gfx::utf8_decode("\xc3\xb1", 2, &cp) == 2 && cp == 0x00f1u);       /* ñ */
    assert(gfx::utf8_decode("\xe2\x82\xac", 3, &cp) == 3 && cp == 0x20acu);   /* € */
    assert(gfx::utf8_decode("\xf0\x9f\x98\x80", 4, &cp) == 4 && cp == 0x1f600u);

    /* Overlong 2-byte encoding of '/' must be rejected as U+FFFD. */
    assert(gfx::utf8_decode("\xc0\xaf", 2, &cp) == 1 && cp == 0xfffdu);
    /* UTF-16 surrogate U+D800 must be rejected. */
    assert(gfx::utf8_decode("\xed\xa0\x80", 3, &cp) == 1 && cp == 0xfffdu);
    /* Truncated multi-byte sequence must consume 1 byte and emit U+FFFD. */
    assert(gfx::utf8_decode("\xe2\x82", 2, &cp) == 1 && cp == 0xfffdu);
    /* Empty input consumes 0 bytes. */
    assert(gfx::utf8_decode("", 0, &cp) == 0 && cp == 0);
}

static void test_font_loading_and_metrics(void) {
    gfx::Font bad;
    assert(!bad.load_file("build/fonts/does_not_exist.ttf", 16));
    assert(!bad.valid());
    const uint8_t garbage[16] = {1, 2, 3, 4};
    assert(!bad.load_memory(garbage, sizeof(garbage), 16));
    assert(!bad.valid());

    gfx::Font regular;
    assert(regular.load_file("build/fonts/Inter-Regular.ttf", 16));
    assert(regular.valid());
    assert(regular.pixel_size() == 16);
    assert(regular.ascent() > 8 && regular.descent() > 0);
    assert(regular.line_height() >= regular.ascent() + regular.descent());

    gfx::TextMetrics m16 = regular.measure_text("WinLinux");
    assert(m16.width > 30 && m16.line_count == 1 && m16.height == regular.line_height());

    assert(regular.set_pixel_size(32));
    gfx::TextMetrics m32 = regular.measure_text("WinLinux");
    assert(m32.width > m16.width + 20);

    gfx::Font semibold;
    assert(semibold.load_file("build/fonts/Inter-SemiBold.ttf", 16));
    assert(semibold.valid());

    gfx::Font mono;
    assert(mono.load_file("build/fonts/CascadiaMono.ttf", 16));
    assert(mono.valid());
    gfx::TextMetrics mi = mono.measure_text("iiii");
    gfx::TextMetrics mw = mono.measure_text("WWWW");
    assert(mi.width > 0 && mi.width == mw.width);
}

static void test_antialiasing_and_kerning(void) {
    gfx::Font font;
    assert(font.load_file("build/fonts/Inter-Regular.ttf", 32));

    /* Verify true OpenType GPOS kerning in Inter. */
    gfx::TextOptions kern_on{};
    kern_on.kerning = true;
    gfx::TextOptions kern_off{};
    kern_off.kerning = false;

    int32_t av_kern = font.measure_text("AVAVAV", kern_on).width;
    int32_t av_nokern = font.measure_text("AVAVAV", kern_off).width;
    assert(av_kern > 0 && av_kern < av_nokern);

    int32_t to_kern = font.measure_text("ToToTo", kern_on).width;
    int32_t to_nokern = font.measure_text("ToToTo", kern_off).width;
    assert(to_kern > 0 && to_kern < to_nokern);

    int32_t a_w = font.measure_text("A", kern_on).width;
    int32_t v_w = font.measure_text("V", kern_on).width;
    int32_t av_w = font.measure_text("AV", kern_on).width;
    assert(av_w < a_w + v_w);

    /* Verify smooth 8-bit antialiasing: curved glyph must have intermediate coverage pixels. */
    uint32_t buf[128 * 64];
    gfx::Canvas c(buf, 128, 64);
    c.clear(gfx::Color::rgb(0, 0, 0));
    font.draw_text(c, 8, 8, "O@e", gfx::Color::rgb(255, 255, 255));

    int solid_pixels = 0;
    int aa_pixels = 0;
    for (int i = 0; i < 128 * 64; i++) {
        uint8_t r = static_cast<uint8_t>((buf[i] >> 16) & 0xffu);
        if (r == 255) {
            solid_pixels++;
        } else if (r > 0) {
            aa_pixels++;
        }
    }
    assert(solid_pixels > 50);
    assert(aa_pixels > 50);
}

static void test_utf8_wrapping_alignment_clipping(void) {
    gfx::Font font;
    assert(font.load_file("build/fonts/Inter-Regular.ttf", 14));

    /* Multi-byte UTF-8 characters (Spanish + Euro) render cleanly. */
    uint32_t buf[200 * 120];
    gfx::Canvas c(buf, 200, 120);
    c.clear(gfx::Color::rgb(10, 12, 16));
    gfx::TextMetrics u = font.draw_text(c, 4, 4, "\xc2\xa1Hola, \xc3\xb1""and\xc3\xba! \xe2\x82\xac",
                                        gfx::Color::rgb(240, 240, 245));
    assert(u.width > 50 && u.line_count == 1);

    /* Invalid UTF-8 does not crash and still renders trailing ASCII. */
    gfx::TextMetrics bad_u = font.measure_text("\xff\xfeOK");
    assert(bad_u.width > 10 && bad_u.line_count == 1);

    /* Explicit newlines (LF and CRLF). */
    gfx::TextMetrics nl = font.measure_text("Line 1\r\nLine 2\nLine 3");
    assert(nl.line_count == 3);
    assert(nl.height == 3 * font.line_height());

    /* Word wrapping enforces max_width. */
    gfx::TextOptions wrap{};
    wrap.max_width = 100;
    gfx::TextMetrics wm =
        font.measure_text("WinLinux renders clean antialiased UTF-8 text with wrapping.", wrap);
    assert(wm.line_count >= 3);
    assert(wm.width <= 100);

    /* Unbreakable long word wraps cleanly at codepoint boundaries without hanging. */
    gfx::TextOptions narrow{};
    narrow.max_width = 40;
    gfx::TextMetrics lw = font.measure_text("Supercalifragilisticexpialidocious", narrow);
    assert(lw.line_count >= 5);
    assert(lw.width <= 40);

    /* Left vs Center vs Right alignment shifts ink horizontally as expected. */
    auto measure_ink_x = [&](gfx::TextAlign align, int32_t &min_x, int32_t &max_x) {
        c.clear(gfx::Color::rgb(0, 0, 0));
        gfx::TextOptions o{};
        o.max_width = 180;
        o.align = align;
        font.draw_text(c, 10, 10, "Hi", gfx::Color::rgb(255, 255, 255), o);
        int32_t min_y = 0, max_y = 0;
        find_ink_bounds(buf, 200, 120, 0x000000u, &min_x, &max_x, &min_y, &max_y);
    };
    int32_t lx0, lx1, cx0, cx1, rx0, rx1;
    measure_ink_x(gfx::TextAlign::Left, lx0, lx1);
    measure_ink_x(gfx::TextAlign::Center, cx0, cx1);
    measure_ink_x(gfx::TextAlign::Right, rx0, rx1);
    assert(lx0 >= 10 && lx0 < 20);
    assert(cx0 > lx0 + 50 && cx1 < rx1 - 50);
    assert(rx1 <= 190 && rx1 > 175);

    /* Clipping strictly blocks writes outside clip rectangle. */
    c.clear(gfx::Color::rgb(20, 24, 30));
    c.set_clip(gfx::Rect{20, 10, 60, 24});
    font.draw_text(c, 5, 5, "Clipped WinLinux text that extends past clip bounds",
                   gfx::Color::rgb(255, 255, 255));
    uint32_t bg = gfx::Color::rgb(20, 24, 30).to_argb();
    for (int32_t y = 0; y < 120; y++) {
        for (int32_t x = 0; x < 200; x++) {
            if (x < 20 || x >= 80 || y < 10 || y >= 34) {
                assert(buf[y * 200 + x] == bg);
            }
        }
    }
}

static void render_scene_text_layout(uint32_t *buf) {
    gfx::Font title_font;
    gfx::Font body_font;
    gfx::Font mono_font;
    assert(title_font.load_file("build/fonts/Inter-SemiBold.ttf", 18));
    assert(body_font.load_file("build/fonts/Inter-Regular.ttf", 13));
    assert(mono_font.load_file("build/fonts/CascadiaMono.ttf", 12));

    gfx::Canvas c(buf, SCENE_W, SCENE_H);
    c.clear(gfx::Color::rgb(22, 26, 34));
    c.fill_rounded_rect(gfx::Rect{6, 6, SCENE_W - 12, SCENE_H - 12}, 8,
                        gfx::Color::rgb(34, 40, 52));
    c.stroke_rounded_rect(gfx::Rect{6, 6, SCENE_W - 12, SCENE_H - 12}, 8, 1,
                          gfx::Color::rgba(140, 180, 255, 160));

    title_font.draw_text(c, 16, 14, "WinLinux \xc3\x97 AV To", gfx::Color::rgb(245, 248, 255));

    gfx::TextOptions body_opts{};
    body_opts.max_width = SCENE_W - 32;
    body_opts.align = gfx::TextAlign::Left;
    body_font.draw_text(c, 16, 40,
                        "UTF-8 text: \xc2\xa1Hola, \xc3\xb1""and\xc3\xba! 100\xe2\x82\xac "
                        "with kerning and word wrapping.",
                        gfx::Color::rgba(210, 220, 235, 230), body_opts);

    gfx::TextOptions mono_opts{};
    mono_opts.max_width = SCENE_W - 32;
    mono_opts.align = gfx::TextAlign::Right;
    mono_font.draw_text(c, 16, 94, "0x1A2B: ready", gfx::Color::rgb(110, 220, 170), mono_opts);
}

int main(int argc, char **argv) {
    bool update_refs = (argc == 2 && strcmp(argv[1], "--update-refs") == 0);

    test_utf8_decode();
    printf("[PASS] test_utf8_decode\n");

    test_font_loading_and_metrics();
    printf("[PASS] test_font_loading_and_metrics\n");

    test_antialiasing_and_kerning();
    printf("[PASS] test_antialiasing_and_kerning\n");

    test_utf8_wrapping_alignment_clipping();
    printf("[PASS] test_utf8_wrapping_alignment_clipping\n");

    uint32_t scene[SCENE_W * SCENE_H];
    render_scene_text_layout(scene);
    const char *ref_path = "tests/ref/text_layout.ppm";
    if (update_refs) {
        if (!write_ppm_p3(ref_path, scene, SCENE_W, SCENE_H)) {
            fprintf(stderr, "[FAIL] could not write %s\n", ref_path);
            return 1;
        }
        printf("[UPDATED] %s\n", ref_path);
    } else {
        if (!compare_with_ref_ppm(ref_path, scene, SCENE_W, SCENE_H)) {
            return 1;
        }
        printf("[PASS] reference image match: text_layout\n");
    }

    printf("All text rendering unit tests passed.\n");
    return 0;
}
