#include "demo_scene.hpp"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t pixel_rgb(const uint32_t *buf, int32_t w, int32_t x, int32_t y) {
    return buf[y * w + x] & 0x00ffffffu;
}

static void test_window_rect_follow_and_clamp(void) {
    /* Centered pointer places window symmetrically around mouse_x, titlebar under mouse_y. */
    gfx::Rect r = gfx::demo_window_rect(800, 600, 400, 300);
    assert(r.w == 360 && r.h == 192);
    assert(r.x == 400 - 180);
    assert(r.y == 300 - 18);

    /* Moving pointer shifts window 1:1 inside the screen interior. */
    gfx::Rect r2 = gfx::demo_window_rect(800, 600, 510, 230);
    assert(r2.x == r.x + 110);
    assert(r2.y == r.y - 70);

    /* Top-left and bottom-right extremes clamp within margins and above the 36px taskbar. */
    gfx::Rect tl = gfx::demo_window_rect(800, 600, 0, 0);
    assert(tl.x == 12 && tl.y == 12);

    gfx::Rect br = gfx::demo_window_rect(800, 600, 799, 599);
    assert(br.x == 800 - 360 - 12);
    assert(br.y == (600 - 36) - 192 - 12);

    /* Small screens shrink window cleanly without negative sizes. */
    gfx::Rect tiny = gfx::demo_window_rect(200, 150, 100, 75);
    assert(tiny.w > 0 && tiny.w <= 200);
    assert(tiny.h > 0 && tiny.h <= 150);
    assert(tiny.x >= 0 && tiny.right() <= 200);
    assert(tiny.y >= 0 && tiny.bottom() <= 150);
}

static void test_render_follow_and_click(void) {
    gfx::DemoFonts fonts;
    assert(fonts.load("build/fonts"));
    assert(fonts.valid());

    const int32_t w = 800;
    const int32_t h = 600;
    uint32_t *buf1 = static_cast<uint32_t *>(calloc(static_cast<size_t>(w * h), sizeof(uint32_t)));
    uint32_t *buf2 = static_cast<uint32_t *>(calloc(static_cast<size_t>(w * h), sizeof(uint32_t)));
    assert(buf1 && buf2);

    gfx::DemoState st;
    memset(&st, 0, sizeof(st));
    st.screen_w = w;
    st.screen_h = h;
    st.refresh_hz = 60;
    st.mouse_x = 400;
    st.mouse_y = 300;
    st.button_down = false;
    st.hw_cursor = false;

    gfx::Cursor cur(w, h);
    cur.move_to(st.mouse_x, st.mouse_y);

    /* Deterministic rendering: two identical renders match bit-for-bit. */
    gfx::Canvas c1(buf1, w, h);
    gfx::Canvas c2(buf2, w, h);
    gfx::demo_render_frame(c1, fonts, st, &cur);
    gfx::demo_render_frame(c2, fonts, st, &cur);
    assert(memcmp(buf1, buf2, static_cast<size_t>(w * h) * sizeof(uint32_t)) == 0);

    /* Backdrop corner, taskbar, window surface, and software cursor pixels are present. */
    uint32_t bg = gfx::Color::rgb(18, 28, 46).to_xrgb();
    uint32_t win_body = gfx::Color::rgb(32, 37, 48).to_xrgb();
    uint32_t taskbar = gfx::Color::rgb(24, 32, 46).to_xrgb();
    gfx::Rect win1 = gfx::demo_window_rect(w, h, st.mouse_x, st.mouse_y);
    assert(pixel_rgb(buf1, w, 10, 10) == bg);
    assert(pixel_rgb(buf1, w, 400, h - 10) == taskbar);
    assert(pixel_rgb(buf1, w, win1.x + 10, win1.y + 180) == win_body);

    /* Title text has bright antialiased ink inside the titlebar. */
    int title_ink = 0;
    for (int32_t y = win1.y + 8; y < win1.y + 30; y++) {
        for (int32_t x = win1.x + 36; x < win1.x + 190; x++) {
            uint32_t rgb = pixel_rgb(buf1, w, x, y);
            if (((rgb >> 16) & 0xffu) > 200u) {
                title_ink++;
            }
        }
    }
    assert(title_ink > 80);

    /* Cursor interior arrow pixel at (mouse_x + 3, mouse_y + 7) is solid white. */
    assert(pixel_rgb(buf1, w, st.mouse_x + 3, st.mouse_y + 7) == 0x00ffffffu);

    /* Move pointer + hold left mouse button: window moves and border switches to accent blue. */
    st.mouse_x = 510;
    st.mouse_y = 230;
    st.button_down = true;
    snprintf(st.last_key, sizeof(st.last_key), "a");
    cur.move_to(st.mouse_x, st.mouse_y);
    gfx::demo_render_frame(c2, fonts, st, &cur);

    gfx::Rect win2 = gfx::demo_window_rect(w, h, st.mouse_x, st.mouse_y);
    /* Previous window bottom-left region is now pure backdrop again. */
    assert(pixel_rgb(buf2, w, win1.x + 10, win1.y + win1.h - 10) == bg);
    /* New window top border at midpoint is Fluent accent blue (#4cc2ff). */
    assert(pixel_rgb(buf2, w, win2.x + win2.w / 2, win2.y) == 0x004cc2ffu);
    /* Cursor arrow moved with the pointer. */
    assert(pixel_rgb(buf2, w, st.mouse_x + 3, st.mouse_y + 7) == 0x00ffffffu);

    free(buf1);
    free(buf2);
}

int main(void) {
    test_window_rect_follow_and_clamp();
    printf("[PASS] test_window_rect_follow_and_clamp\n");

    test_render_follow_and_click();
    printf("[PASS] test_render_follow_and_click\n");

    printf("All gfxdemo unit tests passed.\n");
    return 0;
}
