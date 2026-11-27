#include "input.h"
#include "input_class.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static struct input_event make_ev(uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    return ev;
}

static void test_keymap_us_es_latam(void) {
    struct gfx_keymap km;
    gfx_keymap_init(&km);
    assert(gfx_keymap_load_file(&km, "share/keymaps/us.map") == 0);
    assert(strcmp(km.name, "us") == 0);

    uint32_t cp = 0, mods = 0;
    char u8[8];

    /* Plain 'a' and Shift 'A'. */
    assert(gfx_keymap_feed_key(&km, KEY_A, 1, &cp, u8, &mods) == 1);
    assert(cp == 'a' && strcmp(u8, "a") == 0 && mods == 0);
    assert(gfx_keymap_feed_key(&km, KEY_A, 0, &cp, u8, &mods) == 0);

    assert(gfx_keymap_feed_key(&km, KEY_LEFTSHIFT, 1, &cp, u8, &mods) == 0);
    assert((mods & GFX_MOD_SHIFT) != 0);
    assert(gfx_keymap_feed_key(&km, KEY_A, 1, &cp, u8, &mods) == 1);
    assert(cp == 'A' && strcmp(u8, "A") == 0);

    /* Holding Right Shift while releasing Left Shift preserves GFX_MOD_SHIFT. */
    assert(gfx_keymap_feed_key(&km, KEY_RIGHTSHIFT, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_LEFTSHIFT, 0, &cp, u8, &mods) == 0);
    assert((mods & GFX_MOD_SHIFT) != 0);
    assert(gfx_keymap_feed_key(&km, KEY_RIGHTSHIFT, 0, &cp, u8, &mods) == 0);
    assert((mods & GFX_MOD_SHIFT) == 0);

    /* Caps Lock toggles case for letters only; numbers stay plain. */
    assert(gfx_keymap_feed_key(&km, KEY_CAPSLOCK, 1, &cp, u8, &mods) == 0);
    assert((mods & GFX_MOD_CAPS) != 0);
    assert(gfx_keymap_feed_key(&km, KEY_A, 1, &cp, u8, &mods) == 1 && cp == 'A');
    assert(gfx_keymap_feed_key(&km, KEY_1, 1, &cp, u8, &mods) == 1 && cp == '1');
    assert(gfx_keymap_feed_key(&km, KEY_CAPSLOCK, 1, &cp, u8, &mods) == 0);
    assert((mods & GFX_MOD_CAPS) == 0);

    /* Ctrl suppresses text output while reporting GFX_MOD_CTRL. */
    assert(gfx_keymap_feed_key(&km, KEY_LEFTCTRL, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_C, 1, &cp, u8, &mods) == 0);
    assert(cp == 0 && (mods & GFX_MOD_CTRL) != 0);
    assert(gfx_keymap_feed_key(&km, KEY_LEFTCTRL, 0, &cp, u8, &mods) == 0);

    /* Spanish layout: ñ/Ñ, CapsLock on ñ, AltGr+E = €, dead acute + e = é, dead diaeresis + u = ü. */
    assert(gfx_keymap_load_file(&km, "share/keymaps/es.map") == 0);
    assert(strcmp(km.name, "es") == 0);
    assert(gfx_keymap_feed_key(&km, KEY_SEMICOLON, 1, &cp, u8, &mods) == 1);
    assert(cp == 0x00f1u && strcmp(u8, "\xc3\xb1") == 0);

    /* Caps Lock turns ñ into Ñ. */
    assert(gfx_keymap_feed_key(&km, KEY_CAPSLOCK, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_SEMICOLON, 1, &cp, u8, &mods) == 1);
    assert(cp == 0x00d1u && strcmp(u8, "\xc3\x91") == 0);
    assert(gfx_keymap_feed_key(&km, KEY_CAPSLOCK, 1, &cp, u8, &mods) == 0);

    /* AltGr + E = Euro sign U+20AC. */
    assert(gfx_keymap_feed_key(&km, KEY_RIGHTALT, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_E, 1, &cp, u8, &mods) == 1);
    assert(cp == 0x20acu && strcmp(u8, "\xe2\x82\xac") == 0);
    assert(gfx_keymap_feed_key(&km, KEY_RIGHTALT, 0, &cp, u8, &mods) == 0);

    /* Dead acute (keycode 40 = KEY_APOSTROPHE) + 'e' => 'é'. */
    assert(gfx_keymap_feed_key(&km, KEY_APOSTROPHE, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_E, 1, &cp, u8, &mods) == 1);
    assert(cp == 0x00e9u && strcmp(u8, "\xc3\xa9") == 0);

    /* Shift + dead acute = dead diaeresis + 'u' => 'ü'. */
    assert(gfx_keymap_feed_key(&km, KEY_LEFTSHIFT, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_APOSTROPHE, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_LEFTSHIFT, 0, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_U, 1, &cp, u8, &mods) == 1);
    assert(cp == 0x00fcu && strcmp(u8, "\xc3\xbc") == 0);

    /* Dead acute + space => standalone '´' (U+00B4). */
    assert(gfx_keymap_feed_key(&km, KEY_APOSTROPHE, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_SPACE, 1, &cp, u8, &mods) == 1);
    assert(cp == 0x00b4u);

    /* Dead acute + non-composable 'x' => "´x". */
    assert(gfx_keymap_feed_key(&km, KEY_APOSTROPHE, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_X, 1, &cp, u8, &mods) == 1);
    assert(strcmp(u8, "\xc2\xb4x") == 0);

    /* Latin American layout: AltGr + Q = '@'. */
    assert(gfx_keymap_load_file(&km, "share/keymaps/latam.map") == 0);
    assert(gfx_keymap_feed_key(&km, KEY_RIGHTALT, 1, &cp, u8, &mods) == 0);
    assert(gfx_keymap_feed_key(&km, KEY_Q, 1, &cp, u8, &mods) == 1);
    assert(cp == '@' && strcmp(u8, "@") == 0);
    assert(gfx_keymap_feed_key(&km, KEY_RIGHTALT, 0, &cp, u8, &mods) == 0);
}

static void test_evdev_mouse_abs_touchpad(void) {
    struct gfx_input in;
    gfx_input_init_empty(&in, 1280, 800);
    assert(gfx_keymap_load_file(&in.keymap, "share/keymaps/us.map") == 0);

    /* 1. Relative mouse motion + wheel + left click coalesced across SYN_REPORT. */
    struct gfx_input_dev mouse;
    memset(&mouse, 0, sizeof(mouse));
    mouse.fd = -1;
    mouse.kinds = INPUT_MOUSE;

    struct input_event evs[] = {
        make_ev(EV_REL, REL_X, 12),
        make_ev(EV_REL, REL_X, 8),
        make_ev(EV_REL, REL_Y, -5),
        make_ev(EV_REL, REL_WHEEL, -1),
        make_ev(EV_KEY, BTN_LEFT, 1),
        make_ev(EV_SYN, SYN_REPORT, 0),
        make_ev(EV_KEY, BTN_LEFT, 0),
        make_ev(EV_SYN, SYN_REPORT, 0),
    };
    for (size_t i = 0; i < sizeof(evs) / sizeof(evs[0]); i++) {
        gfx_input_feed_raw(&in, &mouse, &evs[i]);
    }

    struct gfx_input_event out;
    assert(gfx_input_next(&in, &out) == 1 && out.type == GFX_INPUT_POINTER_BUTTON &&
           out.code == BTN_LEFT && out.value == 1);
    assert(gfx_input_next(&in, &out) == 1 && out.type == GFX_INPUT_POINTER_MOTION &&
           out.dx == 20 && out.dy == -5);
    assert(gfx_input_next(&in, &out) == 1 && out.type == GFX_INPUT_POINTER_SCROLL &&
           out.dx == 0 && out.dy == -1);
    assert(gfx_input_next(&in, &out) == 1 && out.type == GFX_INPUT_POINTER_BUTTON &&
           out.code == BTN_LEFT && out.value == 0);
    assert(gfx_input_next(&in, &out) == 0);

    /* 2. Absolute pointer (QEMU usb-tablet: 0..32767) scales cleanly to 1280x800. */
    struct gfx_input_dev tablet;
    memset(&tablet, 0, sizeof(tablet));
    tablet.fd = -1;
    tablet.kinds = INPUT_MOUSE;
    tablet.has_abs = 1;
    tablet.abs_min_x = 0;
    tablet.abs_max_x = 32767;
    tablet.abs_min_y = 0;
    tablet.abs_max_y = 32767;

    struct input_event abs_evs[] = {
        make_ev(EV_ABS, ABS_X, 16384),
        make_ev(EV_ABS, ABS_Y, 32767),
        make_ev(EV_SYN, SYN_REPORT, 0),
    };
    for (size_t i = 0; i < sizeof(abs_evs) / sizeof(abs_evs[0]); i++) {
        gfx_input_feed_raw(&in, &tablet, &abs_evs[i]);
    }
    assert(gfx_input_next(&in, &out) == 1 && out.type == GFX_INPUT_POINTER_ABS);
    assert(out.x >= 639 && out.x <= 640);
    assert(out.y == 799);

    /* 3. Touchpad emits relative motion deltas while BTN_TOUCH is held, no jump after lift. */
    struct gfx_input_dev tp;
    memset(&tp, 0, sizeof(tp));
    tp.fd = -1;
    tp.kinds = INPUT_TOUCHPAD;
    tp.has_abs = 1;
    tp.abs_min_x = 0;
    tp.abs_max_x = 800;
    tp.abs_min_y = 0;
    tp.abs_max_y = 600;

    struct input_event tp_evs[] = {
        /* Finger down at (100, 100): establishes baseline, no motion yet. */
        make_ev(EV_KEY, BTN_TOUCH, 1),
        make_ev(EV_ABS, ABS_X, 100),
        make_ev(EV_ABS, ABS_Y, 100),
        make_ev(EV_SYN, SYN_REPORT, 0),
        /* Slide to (125, 90): emits dx=+25, dy=-10. */
        make_ev(EV_ABS, ABS_X, 125),
        make_ev(EV_ABS, ABS_Y, 90),
        make_ev(EV_SYN, SYN_REPORT, 0),
        /* Lift finger, then touch down far away at (500, 500): must NOT emit jump! */
        make_ev(EV_KEY, BTN_TOUCH, 0),
        make_ev(EV_SYN, SYN_REPORT, 0),
        make_ev(EV_KEY, BTN_TOUCH, 1),
        make_ev(EV_ABS, ABS_X, 500),
        make_ev(EV_ABS, ABS_Y, 500),
        make_ev(EV_SYN, SYN_REPORT, 0),
        /* Move to (510, 515): emits dx=+10, dy=+15. */
        make_ev(EV_ABS, ABS_X, 510),
        make_ev(EV_ABS, ABS_Y, 515),
        make_ev(EV_SYN, SYN_REPORT, 0),
    };
    for (size_t i = 0; i < sizeof(tp_evs) / sizeof(tp_evs[0]); i++) {
        gfx_input_feed_raw(&in, &tp, &tp_evs[i]);
    }
    assert(gfx_input_next(&in, &out) == 1 && out.type == GFX_INPUT_POINTER_MOTION &&
           out.dx == 25 && out.dy == -10);
    assert(gfx_input_next(&in, &out) == 1 && out.type == GFX_INPUT_POINTER_MOTION &&
           out.dx == 10 && out.dy == 15);
    assert(gfx_input_next(&in, &out) == 0);

    gfx_input_close(&in);
}

int main(void) {
    test_keymap_us_es_latam();
    printf("[PASS] test_keymap_us_es_latam\n");

    test_evdev_mouse_abs_touchpad();
    printf("[PASS] test_evdev_mouse_abs_touchpad\n");

    printf("All evdev input unit tests passed.\n");
    return 0;
}
