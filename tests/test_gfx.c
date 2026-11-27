#include "drm.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_parse_color(void) {
    uint32_t c = 0;
    assert(drm_parse_color("1e64c8", &c) == 0 && c == 0x001e64c8u);
    assert(drm_parse_color("#FF00aa", &c) == 0 && c == 0x00ff00aau);
    assert(drm_parse_color("0x000000", &c) == 0 && c == 0x00000000u);
    assert(drm_parse_color("0XFFFFFF", &c) == 0 && c == 0x00ffffffu);

    assert(drm_parse_color(NULL, &c) < 0);
    assert(drm_parse_color("1e64c8", NULL) < 0);
    assert(drm_parse_color("", &c) < 0);
    assert(drm_parse_color("12345", &c) < 0);
    assert(drm_parse_color("1234567", &c) < 0);
    assert(drm_parse_color("gggggg", &c) < 0);
}

static void test_select_preferred_mode(void) {
    struct drm_mode_modeinfo modes[3];
    memset(modes, 0, sizeof(modes));

    modes[0].hdisplay = 1920;
    modes[0].vdisplay = 1080;
    modes[0].vrefresh = 60;

    modes[1].hdisplay = 1280;
    modes[1].vdisplay = 800;
    modes[1].vrefresh = 60;
    modes[1].type = DRM_MODE_TYPE_PREFERRED;

    modes[2].hdisplay = 1024;
    modes[2].vdisplay = 768;
    modes[2].vrefresh = 75;

    assert(drm_select_preferred_mode(NULL, 3) == -1);
    assert(drm_select_preferred_mode(modes, 0) == -1);
    assert(drm_select_preferred_mode(modes, 3) == 1);

    /* Without PREFERRED flag, highest area wins. */
    modes[1].type = 0;
    assert(drm_select_preferred_mode(modes, 3) == 0);

    /* Tie-break by refresh rate. */
    modes[2].hdisplay = 1920;
    modes[2].vdisplay = 1080;
    modes[2].vrefresh = 75;
    assert(drm_select_preferred_mode(modes, 3) == 2);
}

static void test_select_crtc_from_mask(void) {
    uint32_t crtcs[3] = {31, 42, 55};
    assert(drm_select_crtc_from_mask(NULL, 3, 0x7) == 0);
    assert(drm_select_crtc_from_mask(crtcs, 3, 0x0) == 0);
    assert(drm_select_crtc_from_mask(crtcs, 3, 0x1) == 31);
    assert(drm_select_crtc_from_mask(crtcs, 3, 0x2) == 42);
    assert(drm_select_crtc_from_mask(crtcs, 3, 0x4) == 55);
    assert(drm_select_crtc_from_mask(crtcs, 3, 0x8) == 0);
}

static void test_fb_fill_solid(void) {
    /* 3x2 framebuffer with 16-byte pitch (4-byte trailing row padding). */
    uint8_t buf[32];
    memset(buf, 0xaa, sizeof(buf));

    struct drm_fb fb;
    memset(&fb, 0, sizeof(fb));
    fb.width = 3;
    fb.height = 2;
    fb.pitch = 16;
    fb.size = sizeof(buf);
    fb.map = buf;

    drm_fb_fill_solid(&fb, 0xff112233u);

    for (uint32_t y = 0; y < 2; y++) {
        const uint32_t *row = (const uint32_t *)(const void *)(buf + y * 16);
        for (uint32_t x = 0; x < 3; x++) {
            assert(row[x] == 0x00112233u);
        }
        /* Trailing padding bytes untouched. */
        assert(row[3] == 0xaaaaaaaau);
    }
}

int main(void) {
    test_parse_color();
    test_select_preferred_mode();
    test_select_crtc_from_mask();
    test_fb_fill_solid();
    printf("[OK] all gfx DRM unit tests passed\n");
    return 0;
}
