#include "input_class.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

/* Builds the capabilities of a typical PS/2 or USB keyboard. */
static void keyboard_caps(struct input_caps *c) {
    memset(c, 0, sizeof(*c));
    input_set_bit(c->ev, EV_KEY);
    input_set_bit(c->ev, EV_LED);
    input_set_bit(c->ev, EV_REP);
    for (unsigned int k = KEY_ESC; k <= KEY_KPDOT; k++) {
        input_set_bit(c->key, k);
    }
}

static void test_keyboard_and_mouse(void) {
    struct input_caps c;
    keyboard_caps(&c);
    assert(input_classify(&c) == INPUT_KEYBOARD);

    memset(&c, 0, sizeof(c));
    input_set_bit(c.ev, EV_KEY);
    input_set_bit(c.ev, EV_REL);
    input_set_bit(c.key, BTN_LEFT);
    input_set_bit(c.key, BTN_RIGHT);
    input_set_bit(c.rel, REL_X);
    input_set_bit(c.rel, REL_Y);
    input_set_bit(c.rel, REL_WHEEL);
    assert(input_classify(&c) == INPUT_MOUSE);

    /* Absolute pointer (QEMU usb-tablet, VMware mouse). */
    memset(&c, 0, sizeof(c));
    input_set_bit(c.ev, EV_KEY);
    input_set_bit(c.ev, EV_ABS);
    input_set_bit(c.key, BTN_LEFT);
    input_set_bit(c.abs, ABS_X);
    input_set_bit(c.abs, ABS_Y);
    assert(input_classify(&c) == INPUT_MOUSE);

    /* Keyboard with a built-in pointing stick reports both. */
    keyboard_caps(&c);
    input_set_bit(c.ev, EV_REL);
    input_set_bit(c.key, BTN_LEFT);
    input_set_bit(c.rel, REL_X);
    input_set_bit(c.rel, REL_Y);
    assert(input_classify(&c) == (INPUT_KEYBOARD | INPUT_MOUSE));
}

static void test_touch_devices(void) {
    struct input_caps c;

    /* Laptop touchpad: absolute axes, finger tool, clickpad, not a direct-touch screen. */
    memset(&c, 0, sizeof(c));
    input_set_bit(c.ev, EV_KEY);
    input_set_bit(c.ev, EV_ABS);
    input_set_bit(c.key, BTN_LEFT);
    input_set_bit(c.key, BTN_TOUCH);
    input_set_bit(c.key, BTN_TOOL_FINGER);
    input_set_bit(c.key, BTN_TOOL_DOUBLETAP);
    input_set_bit(c.abs, ABS_X);
    input_set_bit(c.abs, ABS_Y);
    input_set_bit(c.abs, ABS_MT_POSITION_X);
    input_set_bit(c.abs, ABS_MT_POSITION_Y);
    input_set_bit(c.prop, INPUT_PROP_POINTER);
    input_set_bit(c.prop, INPUT_PROP_BUTTONPAD);
    assert(input_classify(&c) == INPUT_TOUCHPAD);

    /* The same axes on a direct-touch device are a touchscreen. */
    memset(c.prop, 0, sizeof(c.prop));
    input_set_bit(c.prop, INPUT_PROP_DIRECT);
    assert(input_classify(&c) == INPUT_TOUCHSCREEN);

    /* Pen tablet. */
    memset(&c, 0, sizeof(c));
    input_set_bit(c.ev, EV_KEY);
    input_set_bit(c.ev, EV_ABS);
    input_set_bit(c.key, BTN_TOOL_PEN);
    input_set_bit(c.key, BTN_STYLUS);
    input_set_bit(c.key, BTN_TOUCH);
    input_set_bit(c.abs, ABS_X);
    input_set_bit(c.abs, ABS_Y);
    assert(input_classify(&c) == INPUT_TABLET);

    /* Gamepad. */
    memset(&c, 0, sizeof(c));
    input_set_bit(c.ev, EV_KEY);
    input_set_bit(c.ev, EV_ABS);
    input_set_bit(c.key, BTN_A);
    input_set_bit(c.abs, ABS_X);
    input_set_bit(c.abs, ABS_Y);
    assert(input_classify(&c) == INPUT_JOYSTICK);
}

static void test_other_devices(void) {
    struct input_caps c;
    memset(&c, 0, sizeof(c));
    input_set_bit(c.ev, EV_KEY);
    input_set_bit(c.key, KEY_POWER);
    assert(input_classify(&c) == 0);

    /* Key bits without EV_KEY are ignored. */
    keyboard_caps(&c);
    memset(c.ev, 0, sizeof(c.ev));
    assert(input_classify(&c) == 0);
}

int main(void) {
    RUN_TEST(test_keyboard_and_mouse);
    RUN_TEST(test_touch_devices);
    RUN_TEST(test_other_devices);
    printf("All %d input unit tests passed.\n", tests_run);
    return 0;
}
