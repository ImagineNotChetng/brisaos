#include "drm.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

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

    /* Clipped rectangle fill inside the 3x2 framebuffer. */
    drm_fb_fill_rect(&fb, 1, 0, 10, 1, 0x00ffffffu);
    const uint32_t *row0 = (const uint32_t *)(const void *)buf;
    const uint32_t *row1 = (const uint32_t *)(const void *)(buf + 16);
    assert(row0[0] == 0x00112233u);
    assert(row0[1] == 0x00ffffffu);
    assert(row0[2] == 0x00ffffffu);
    assert(row0[3] == 0xaaaaaaaau);
    assert(row1[0] == 0x00112233u);
    assert(row1[1] == 0x00112233u);
}

static void test_swapchain_and_flip_events(void) {
    struct drm_swapchain sc;
    memset(&sc, 0, sizeof(sc));
    sc.bufs[0].fb_id = 10;
    sc.bufs[1].fb_id = 20;
    sc.front = 0;
    assert(drm_swapchain_back(&sc)->fb_id == 20);
    sc.front = 1;
    assert(drm_swapchain_back(&sc)->fb_id == 10);

    /* Stream containing a VBLANK event followed by a FLIP_COMPLETE event. */
    struct {
        struct drm_event_vblank first;
        struct drm_event_vblank second;
    } stream;
    memset(&stream, 0, sizeof(stream));
    stream.first.base.type = DRM_EVENT_VBLANK;
    stream.first.base.length = sizeof(struct drm_event_vblank);
    stream.first.user_data = 99;
    stream.first.sequence = 100;

    stream.second.base.type = DRM_EVENT_FLIP_COMPLETE;
    stream.second.base.length = sizeof(struct drm_event_vblank);
    stream.second.user_data = 7;
    stream.second.sequence = 101;
    stream.second.tv_sec = 42;
    stream.second.tv_usec = 500000;
    stream.second.crtc_id = 31;

    struct drm_flip_event out;
    memset(&out, 0, sizeof(out));
    assert(drm_parse_flip_events((const uint8_t *)&stream, sizeof(stream), 8, &out) == 0);
    assert(drm_parse_flip_events((const uint8_t *)&stream, sizeof(stream), 7, &out) == 1);
    assert(out.user_data == 7);
    assert(out.sequence == 101);
    assert(out.tv_sec == 42 && out.tv_usec == 500000);
    assert(out.crtc_id == 31);

    /* Wildcard cookie (0) matches any flip event. */
    memset(&out, 0, sizeof(out));
    assert(drm_parse_flip_events((const uint8_t *)&stream, sizeof(stream), 0, &out) == 1);
    assert(out.sequence == 101);

    /* Malformed event length (shorter than header) returns -1. */
    struct drm_event bad = {.type = DRM_EVENT_FLIP_COMPLETE, .length = 4};
    assert(drm_parse_flip_events((const uint8_t *)&bad, sizeof(bad), 0, &out) == -1);
}

static void test_mode_handling_and_hotplug(void) {
    assert(strcmp(drm_connector_type_name(DRM_MODE_CONNECTOR_VIRTUAL), "Virtual") == 0);
    assert(strcmp(drm_connector_type_name(DRM_MODE_CONNECTOR_HDMIA), "HDMI-A") == 0);
    assert(strcmp(drm_connector_type_name(DRM_MODE_CONNECTOR_DisplayPort), "DP") == 0);
    assert(strcmp(drm_connector_type_name(999), "Unknown") == 0);

    /* Mode spec parsing: WxH and WxH@HZ. */
    uint32_t w = 0, h = 0, hz = 0;
    assert(drm_parse_mode_spec("1280x800", &w, &h, &hz) == 0 && w == 1280 && h == 800 && hz == 0);
    assert(drm_parse_mode_spec("1920X1080@60", &w, &h, &hz) == 0 && w == 1920 && h == 1080 &&
           hz == 60);
    assert(drm_parse_mode_spec("0x600", &w, &h, &hz) < 0);
    assert(drm_parse_mode_spec("800x600@0", &w, &h, &hz) < 0);
    assert(drm_parse_mode_spec("800x600@", &w, &h, &hz) < 0);
    assert(drm_parse_mode_spec("800x600@60hz", &w, &h, &hz) < 0);
    assert(drm_parse_mode_spec("bad", &w, &h, &hz) < 0);

    /* Refresh rate calculation fallback when vrefresh == 0. */
    struct drm_mode_modeinfo m[3];
    memset(m, 0, sizeof(m));
    m[0].hdisplay = 1024;
    m[0].vdisplay = 768;
    m[0].clock = 65000; /* 65 MHz / (1344 * 806) ~= 60 Hz */
    m[0].htotal = 1344;
    m[0].vtotal = 806;
    assert(drm_mode_refresh_hz(&m[0]) == 60);

    m[1].hdisplay = 1024;
    m[1].vdisplay = 768;
    m[1].vrefresh = 75;

    m[2].hdisplay = 1280;
    m[2].vdisplay = 800;
    m[2].vrefresh = 60;
    m[2].type = DRM_MODE_TYPE_PREFERRED;

    assert(drm_find_mode(m, 3, 1024, 768, 60) == 0);
    assert(drm_find_mode(m, 3, 1024, 768, 75) == 1);
    assert(drm_find_mode(m, 3, 1024, 768, 0) == 1); /* highest refresh when hz == 0 */
    assert(drm_find_mode(m, 3, 1280, 800, 0) == 2);
    assert(drm_find_mode(m, 3, 640, 480, 0) == -1);
    assert(drm_modes_equal(&m[0], &m[0]) == 1);
    assert(drm_modes_equal(&m[0], &m[1]) == 0);

    /* DRM hotplug uevent parsing. */
    const char hp_ev[] = "change@/devices/pci0000:00/drm/card0\0SUBSYSTEM=drm\0HOTPLUG=1\0";
    const char non_hp[] = "change@/devices/pci0000:00/drm/card0\0SUBSYSTEM=drm\0HOTPLUG=0\0";
    const char other_sub[] = "change@/devices/usb\0SUBSYSTEM=usb\0HOTPLUG=1\0";
    assert(drm_is_hotplug_uevent(hp_ev, sizeof(hp_ev)) == 1);
    assert(drm_is_hotplug_uevent(non_hp, sizeof(non_hp)) == 0);
    assert(drm_is_hotplug_uevent(other_sub, sizeof(other_sub)) == 0);
}

static void test_cursor_premultiply_and_blit(void) {
    assert(drm_argb_premultiply(0x00abcdefu) == 0x00000000u);
    assert(drm_argb_premultiply(0xff112233u) == 0xff112233u);
    assert(drm_argb_premultiply(0x80ffffffu) == 0x80808080u);
    assert(drm_argb_premultiply(0x80ff0080u) == 0x80800040u);

    /* 4x3 cursor dumb buffer with 20-byte pitch (4-byte trailing row padding). */
    uint8_t buf[3 * 20];
    memset(buf, 0xcc, sizeof(buf));
    struct drm_cursor cur;
    memset(&cur, 0, sizeof(cur));
    cur.width = 4;
    cur.height = 3;
    cur.pitch = 20;
    cur.size = sizeof(buf);
    cur.map = buf;

    uint32_t sprite[2 * 2] = {
        0xffffffffu, 0x80ffffffu,
        0x00123456u, 0xff102030u,
    };
    drm_cursor_blit_argb(&cur, sprite, 2, 2);

    const uint32_t *r0 = (const uint32_t *)(const void *)(buf + 0);
    const uint32_t *r1 = (const uint32_t *)(const void *)(buf + 20);
    const uint32_t *r2 = (const uint32_t *)(const void *)(buf + 40);
    assert(r0[0] == 0xffffffffu && r0[1] == 0x80808080u && r0[2] == 0u && r0[3] == 0u);
    assert(r1[0] == 0x00000000u && r1[1] == 0xff102030u && r1[2] == 0u && r1[3] == 0u);
    assert(r2[0] == 0u && r2[1] == 0u && r2[2] == 0u && r2[3] == 0u);
    /* Trailing pitch padding untouched. */
    assert(r0[4] == 0xccccccccu && r1[4] == 0xccccccccu && r2[4] == 0xccccccccu);
}

static void test_async_flip_event_handler(void) {
    int fds[2] = {-1, -1};
    int prc = pipe(fds);
    assert(prc == 0);

    struct drm_device dev;
    memset(&dev, 0, sizeof(dev));
    dev.fd = fds[0];

    struct drm_swapchain sc;
    memset(&sc, 0, sizeof(sc));
    sc.front = 0;

    struct drm_event_vblank ev;
    memset(&ev, 0, sizeof(ev));
    ev.base.type = DRM_EVENT_FLIP_COMPLETE;
    ev.base.length = sizeof(ev);
    ev.user_data = 1;
    ev.sequence = 7;
    ev.tv_sec = 5;
    ev.tv_usec = 250000;
    ev.crtc_id = 31;

    ssize_t w1 = write(fds[1], &ev, sizeof(ev));
    int rc1 = drm_swapchain_handle_flip_event(&dev, &sc, 1);
    int front1 = sc.front;
    uint64_t flips1 = sc.flip_count;
    uint32_t seq1 = sc.last_sequence;
    uint64_t ts1 = sc.last_time_us;

    /* Non-matching cookie returns 0 without advancing swapchain state. */
    ev.user_data = 99;
    ssize_t w2 = write(fds[1], &ev, sizeof(ev));
    int rc2 = drm_swapchain_handle_flip_event(&dev, &sc, 2);
    int front2 = sc.front;
    uint64_t flips2 = sc.flip_count;

    close(fds[0]);
    close(fds[1]);

    assert(w1 == (ssize_t)sizeof(ev));
    assert(rc1 == 1);
    assert(front1 == 1);
    assert(flips1 == 1);
    assert(seq1 == 7);
    assert(ts1 == 5250000ull);
    assert(w2 == (ssize_t)sizeof(ev));
    assert(rc2 == 0);
    assert(front2 == 1);
    assert(flips2 == 1);

    /* Invalid device fd rejected cleanly. */
    dev.fd = -1;
    assert(drm_swapchain_flip_async(&dev, &sc, NULL) < 0);
    assert(drm_swapchain_handle_flip_event(&dev, &sc, 0) < 0);
}

int main(void) {
    test_parse_color();
    test_select_preferred_mode();
    test_select_crtc_from_mask();
    test_fb_fill_solid();
    test_swapchain_and_flip_events();
    test_mode_handling_and_hotplug();
    test_cursor_premultiply_and_blit();
    test_async_flip_event_handler();
    printf("[OK] all gfx DRM unit tests passed\n");
    return 0;
}
