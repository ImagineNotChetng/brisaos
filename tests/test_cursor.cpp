#include "cursor.hpp"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static constexpr int32_t SCENE_W = 96;
static constexpr int32_t SCENE_H = 48;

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

static void test_cursor_sprites_and_state(void) {
    gfx::CursorSprite arrow = gfx::make_cursor_sprite(gfx::CursorShape::Arrow);
    assert(arrow.valid());
    assert(arrow.width == 24 && arrow.height == 24);
    assert(arrow.hot_x == 1 && arrow.hot_y == 1);
    /* Outer bottom-right corner must be transparent; interior arrow must be solid white. */
    assert(((arrow.pixels[23 * 24 + 23] >> 24) & 0xffu) == 0u);
    assert(arrow.pixels[8 * 24 + 4] == 0xffffffffu);
    /* Must have antialiased edge/shadow pixels with partial alpha. */
    int partial_alpha = 0;
    for (int i = 0; i < arrow.width * arrow.height; i++) {
        uint8_t a = static_cast<uint8_t>((arrow.pixels[i] >> 24) & 0xffu);
        if (a > 0 && a < 255) {
            partial_alpha++;
        }
    }
    assert(partial_alpha > 15);

    gfx::CursorSprite ibeam = gfx::make_cursor_sprite(gfx::CursorShape::IBeam);
    assert(ibeam.valid() && ibeam.hot_x == 8 && ibeam.hot_y == 11);
    gfx::CursorSprite cross = gfx::make_cursor_sprite(gfx::CursorShape::Crosshair);
    assert(cross.valid() && cross.hot_x == 10 && cross.hot_y == 10);

    /* Clamping, relative motion, visibility, and Auto vs Hardware fallback without DRM device. */
    gfx::Cursor cur(640, 480);
    assert(cur.x() == 320 && cur.y() == 240 && cur.visible() && !cur.using_hardware());
    cur.move_to(-50, 999);
    assert(cur.x() == 0 && cur.y() == 479);
    cur.move_by(100, -100);
    assert(cur.x() == 100 && cur.y() == 379);
    cur.set_bounds(80, 60);
    assert(cur.x() == 79 && cur.y() == 59);

    assert(cur.attach_drm(nullptr, gfx::CursorMode::Auto));
    assert(!cur.using_hardware());
    assert(cur.attach_drm(nullptr, gfx::CursorMode::Software));
    assert(!cur.using_hardware());
    assert(!cur.attach_drm(nullptr, gfx::CursorMode::Hardware));
    assert(!cur.using_hardware());

    /* Hidden cursor must not touch canvas pixels. */
    uint32_t fb[32 * 32];
    gfx::Canvas c(fb, 32, 32);
    c.clear(gfx::Color::rgb(10, 20, 30));
    cur.set_bounds(32, 32);
    cur.move_to(8, 8);
    cur.set_visible(false);
    cur.draw_software(c);
    uint32_t bg = gfx::Color::rgb(10, 20, 30).to_argb();
    for (int i = 0; i < 32 * 32; i++) {
        assert(fb[i] == bg);
    }
}

static void render_scene_cursor_sw(uint32_t *buf) {
    gfx::Canvas c(buf, SCENE_W, SCENE_H);
    c.clear(gfx::Color::rgb(28, 56, 92));
    c.fill_rect(gfx::Rect{0, 24, SCENE_W, 24}, gfx::Color::rgb(225, 232, 242));

    gfx::Cursor cur(SCENE_W, SCENE_H);
    cur.set_shape(gfx::CursorShape::Arrow);
    cur.move_to(10, 8);
    cur.draw_software(c);

    cur.set_shape(gfx::CursorShape::IBeam);
    cur.move_to(44, 24);
    cur.draw_software(c);

    cur.set_shape(gfx::CursorShape::Crosshair);
    cur.move_to(72, 24);
    cur.draw_software(c);

    /* Edge-clipped arrow near bottom-right corner. */
    cur.set_shape(gfx::CursorShape::Arrow);
    cur.move_to(SCENE_W - 6, SCENE_H - 8);
    cur.draw_software(c);
}

int main(int argc, char **argv) {
    bool update_refs = (argc == 2 && strcmp(argv[1], "--update-refs") == 0);

    test_cursor_sprites_and_state();
    printf("[PASS] test_cursor_sprites_and_state\n");

    uint32_t scene[SCENE_W * SCENE_H];
    render_scene_cursor_sw(scene);
    const char *ref_path = "tests/ref/cursor_sw.ppm";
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
        printf("[PASS] reference image match: cursor_sw\n");
    }

    printf("All cursor unit tests passed.\n");
    return 0;
}
