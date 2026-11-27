#include "canvas.hpp"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static constexpr int32_t SCENE_W = 64;
static constexpr int32_t SCENE_H = 64;

/* Writes a Canvas buffer as a plain-text ASCII PPM (P3) file. */
static bool write_ppm_p3(const char *path, const uint32_t *pixels, int32_t w, int32_t h) {
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    fprintf(f, "P3\n%d %d\n255\n", w, h);
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            uint32_t px = pixels[y * w + x];
            unsigned r = (px >> 16) & 0xffu;
            unsigned g = (px >> 8) & 0xffu;
            unsigned b = px & 0xffu;
            fprintf(f, "%u %u %u%c", r, g, b, (x + 1 == w) ? '\n' : ' ');
        }
    }
    return fclose(f) == 0;
}

/* Reads a plain-text ASCII PPM (P3) reference image and compares it pixel-for-pixel. */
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

/* Scene 1: opaque and translucent rectangles, Porter-Duff blending, and non-overlapping strokes. */
static void render_scene_rect_blend(uint32_t *buf) {
    gfx::Canvas c(buf, SCENE_W, SCENE_H);
    c.clear(gfx::Color::rgb(24, 28, 36));
    c.fill_rect(gfx::Rect{4, 4, 30, 30}, gfx::Color::rgb(220, 40, 40));
    c.fill_rect(gfx::Rect{18, 14, 30, 30}, gfx::Color::rgba(40, 200, 80, 128));
    c.fill_rect(gfx::Rect{10, 26, 36, 26}, gfx::Color::rgba(40, 120, 240, 160));
    c.stroke_rect(gfx::Rect{40, 6, 20, 20}, 3, gfx::Color::rgba(255, 220, 40, 128));
    c.stroke_rect(gfx::Rect{38, 36, 22, 22}, 2, gfx::Color::rgb(240, 240, 245));
}

/* Scene 2: Windows-11-style rounded cards, pill button, and single-pass rounded borders. */
static void render_scene_rounded_rect(uint32_t *buf) {
    gfx::Canvas c(buf, SCENE_W, SCENE_H);
    c.clear(gfx::Color::rgb(20, 24, 32));
    c.fill_rounded_rect(gfx::Rect{4, 4, 56, 56}, 12, gfx::Color::rgb(42, 48, 62));
    c.stroke_rounded_rect(gfx::Rect{4, 4, 56, 56}, 12, 2, gfx::Color::rgba(140, 180, 255, 180));
    c.fill_rounded_rect(gfx::Rect{12, 12, 40, 18}, 6, gfx::Color::rgb(0, 120, 212));
    c.fill_rounded_rect(gfx::Rect{14, 36, 36, 16}, 8, gfx::Color::rgba(255, 255, 255, 96));
    c.stroke_rounded_rect(gfx::Rect{14, 36, 36, 16}, 8, 1, gfx::Color::rgb(220, 230, 245));
}

/* Scene 3: crisp Bresenham lines, Xiaolin Wu anti-aliased lines, and thick rounded-cap lines. */
static void render_scene_lines(uint32_t *buf) {
    gfx::Canvas c(buf, SCENE_W, SCENE_H);
    c.clear(gfx::Color::rgb(16, 18, 24));
    c.draw_line(4, 6, 59, 6, gfx::Color::rgb(255, 90, 90));
    c.draw_line(6, 4, 6, 59, gfx::Color::rgb(90, 255, 120));
    c.draw_line(10, 10, 54, 54, gfx::Color::rgb(90, 170, 255));
    c.draw_line_aa(54, 10, 10, 54, gfx::Color::rgb(255, 210, 80));
    c.draw_line_aa(12, 22, 58, 36, gfx::Color::rgba(220, 120, 255, 200));
    c.draw_line_thick(14, 46, 54, 24, 5, gfx::Color::rgba(0, 210, 200, 160));
}

/* Scene 4: clipping prevents any primitive from writing outside the active clip rect. */
static void render_scene_clipping(uint32_t *buf) {
    gfx::Canvas c(buf, SCENE_W, SCENE_H);
    c.clear(gfx::Color::rgb(30, 32, 40));
    c.set_clip(gfx::Rect{12, 12, 40, 40});
    c.fill_rect(gfx::Rect{0, 0, 64, 64}, gfx::Color::rgb(45, 70, 110));
    c.fill_rounded_rect(gfx::Rect{-6, 4, 40, 40}, 10, gfx::Color::rgba(240, 110, 60, 200));
    c.stroke_rounded_rect(gfx::Rect{24, 20, 38, 38}, 8, 3, gfx::Color::rgb(255, 255, 255));
    c.draw_line(-10, -10, 80, 74, gfx::Color::rgb(255, 230, 80));
    c.draw_line_aa(0, 58, 63, 6, gfx::Color::rgb(120, 255, 160));
    c.draw_line_thick(4, 32, 60, 32, 6, gfx::Color::rgba(200, 80, 240, 150));

    /* Nested intersection shrinks clip further. */
    c.intersect_clip(gfx::Rect{20, 20, 24, 24});
    c.fill_rect(gfx::Rect{0, 0, 64, 64}, gfx::Color::rgba(255, 255, 255, 64));

    /* Empty clip must draw nothing. */
    c.intersect_clip(gfx::Rect{0, 0, 5, 5});
    assert(c.clip().empty());
    c.fill_rect(gfx::Rect{0, 0, 64, 64}, gfx::Color::rgb(255, 0, 255));
}

static void test_analytical_invariants(void) {
    /* 1. Exact Porter-Duff blending (opaque dst and translucent dst). */
    uint32_t dst_black = gfx::Color::rgb(0, 0, 0).to_argb();
    uint32_t half_white = gfx::blend_argb(dst_black, gfx::Color::rgba(255, 255, 255, 128));
    assert(half_white == 0xff808080u);

    uint32_t dst_zero = 0x00000000u;
    uint32_t over_empty = gfx::blend_argb(dst_zero, gfx::Color::rgba(100, 150, 200, 128));
    assert(over_empty == 0x806496c8u);

    /* 2. Stride padding preservation (width=4, height=3, stride=24 bytes => 2 padding uint32s). */
    uint32_t padded[3 * 6];
    for (int i = 0; i < 18; i++) {
        padded[i] = 0xdeadbeefu;
    }
    gfx::Canvas pc(padded, 4, 3, 24);
    pc.clear(gfx::Color::rgb(10, 20, 30));
    pc.fill_rect(gfx::Rect{1, 1, 2, 1}, gfx::Color::rgb(200, 100, 50));
    for (int y = 0; y < 3; y++) {
        assert(padded[y * 6 + 4] == 0xdeadbeefu);
        assert(padded[y * 6 + 5] == 0xdeadbeefu);
    }
    assert(pc.get_pixel(1, 1) == 0xffc86432u);
    assert(pc.get_pixel(0, 0) == 0xff0a141eu);

    /* 3. Four-way symmetry of rounded rectangles and monotonic AA corner ramp. */
    uint32_t sym[32 * 32];
    gfx::Canvas sc(sym, 32, 32);
    sc.clear(gfx::Color::rgb(0, 0, 0));
    sc.fill_rounded_rect(gfx::Rect{2, 2, 28, 28}, 8, gfx::Color::rgb(255, 255, 255));
    for (int32_t y = 0; y < 32; y++) {
        for (int32_t x = 0; x < 32; x++) {
            uint32_t p = sc.get_pixel(x, y);
            assert(p == sc.get_pixel(31 - x, y));
            assert(p == sc.get_pixel(x, 31 - y));
            assert(p == sc.get_pixel(31 - x, 31 - y));
        }
    }
    /* Extreme corner pixel outside radius is untouched; center is solid white. */
    assert(sc.get_pixel(2, 2) == 0xff000000u);
    assert(sc.get_pixel(16, 16) == 0xffffffffu);

    /* 4. Translucent stroke_rect does NOT double-blend corners. */
    uint32_t sb[16 * 16];
    gfx::Canvas stc(sb, 16, 16);
    stc.clear(gfx::Color::rgb(0, 0, 0));
    stc.stroke_rect(gfx::Rect{2, 2, 12, 12}, 2, gfx::Color::rgba(200, 100, 50, 128));
    uint32_t corner = stc.get_pixel(2, 2);
    uint32_t edge = stc.get_pixel(8, 2);
    assert(corner == edge);
    assert(stc.get_pixel(8, 8) == 0xff000000u);

    /* 5. Clipping strictly blocks writes outside clip region. */
    uint32_t cb[SCENE_W * SCENE_H];
    render_scene_clipping(cb);
    uint32_t bg = gfx::Color::rgb(30, 32, 40).to_argb();
    for (int32_t y = 0; y < SCENE_H; y++) {
        for (int32_t x = 0; x < SCENE_W; x++) {
            if (x < 12 || x >= 52 || y < 12 || y >= 52) {
                assert(cb[y * SCENE_W + x] == bg);
            }
        }
    }

    /* 6. Extreme line coordinates clip safely without hanging or crashing. */
    stc.clear(gfx::Color::rgb(0, 0, 0));
    stc.draw_line(-1000000, -1000000, 1000000, 1000000, gfx::Color::rgb(255, 255, 255));
    assert(stc.get_pixel(8, 8) == 0xffffffffu);
    assert(stc.get_pixel(0, 15) == 0xff000000u);
}

struct Scene {
    const char *name;
    const char *ref_path;
    void (*render)(uint32_t *buf);
};

int main(int argc, char **argv) {
    bool update_refs = (argc == 2 && strcmp(argv[1], "--update-refs") == 0);

    test_analytical_invariants();
    printf("[PASS] test_analytical_invariants\n");

    const Scene scenes[] = {
        {"rect_blend", "tests/ref/rect_blend.ppm", render_scene_rect_blend},
        {"rounded_rect", "tests/ref/rounded_rect.ppm", render_scene_rounded_rect},
        {"lines", "tests/ref/lines.ppm", render_scene_lines},
        {"clipping", "tests/ref/clipping.ppm", render_scene_clipping},
    };

    uint32_t buf[SCENE_W * SCENE_H];
    for (size_t i = 0; i < sizeof(scenes) / sizeof(scenes[0]); i++) {
        memset(buf, 0, sizeof(buf));
        scenes[i].render(buf);
        if (update_refs) {
            if (!write_ppm_p3(scenes[i].ref_path, buf, SCENE_W, SCENE_H)) {
                fprintf(stderr, "[FAIL] could not write %s\n", scenes[i].ref_path);
                return 1;
            }
            printf("[UPDATED] %s\n", scenes[i].ref_path);
        } else {
            if (!compare_with_ref_ppm(scenes[i].ref_path, buf, SCENE_W, SCENE_H)) {
                return 1;
            }
            printf("[PASS] reference image match: %s\n", scenes[i].name);
        }
    }

    printf("All 2D canvas unit tests passed.\n");
    return 0;
}
