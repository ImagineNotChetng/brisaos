#ifndef WINLINUX_INPUT_CLASS_H
#define WINLINUX_INPUT_CLASS_H

#include <linux/input.h>

#define INPUT_NLONGS(bits) (((bits) + 8 * sizeof(unsigned long) - 1) / (8 * sizeof(unsigned long)))

/* Capability bitmaps of one evdev device, as returned by EVIOCGBIT / EVIOCGPROP. */
struct input_caps {
    unsigned long ev[INPUT_NLONGS(EV_CNT)];
    unsigned long key[INPUT_NLONGS(KEY_CNT)];
    unsigned long rel[INPUT_NLONGS(REL_CNT)];
    unsigned long abs[INPUT_NLONGS(ABS_CNT)];
    unsigned long prop[INPUT_NLONGS(INPUT_PROP_CNT)];
};

/* Device kinds; a device may be several at once (e.g. a keyboard with a touchpad). */
enum {
    INPUT_KEYBOARD = 1 << 0,
    INPUT_MOUSE = 1 << 1,
    INPUT_TOUCHPAD = 1 << 2,
    INPUT_TOUCHSCREEN = 1 << 3,
    INPUT_TABLET = 1 << 4,
    INPUT_JOYSTICK = 1 << 5,
};

/* Returns 1 if bit is set in a capability bitmap. */
static inline int input_bit(const unsigned long *bits, unsigned int bit) {
    return (int)((bits[bit / (8 * sizeof(unsigned long))] >> (bit % (8 * sizeof(unsigned long)))) & 1UL);
}

/* Sets bit in a capability bitmap. */
static inline void input_set_bit(unsigned long *bits, unsigned int bit) {
    bits[bit / (8 * sizeof(unsigned long))] |= 1UL << (bit % (8 * sizeof(unsigned long)));
}

/* Classifies a device from its capabilities (same idea as udev's input_id). Returns a mask
 * of INPUT_* kinds, 0 if it is none of them (e.g. a power button).
 */
static inline int input_classify(const struct input_caps *c) {
    int kinds = 0;
    int has_keys = input_bit(c->ev, EV_KEY);

    if (input_bit(c->ev, EV_ABS) && input_bit(c->abs, ABS_X) && input_bit(c->abs, ABS_Y)) {
        if (has_keys && (input_bit(c->key, BTN_STYLUS) || input_bit(c->key, BTN_TOOL_PEN))) {
            kinds |= INPUT_TABLET;
        } else if (has_keys && input_bit(c->key, BTN_TOOL_FINGER) &&
                   !input_bit(c->prop, INPUT_PROP_DIRECT)) {
            kinds |= INPUT_TOUCHPAD;
        } else if (has_keys && input_bit(c->key, BTN_TOUCH)) {
            kinds |= INPUT_TOUCHSCREEN;
        } else if (has_keys && input_bit(c->key, BTN_LEFT)) {
            kinds |= INPUT_MOUSE; /* absolute pointer, e.g. QEMU usb-tablet */
        } else if (has_keys && (input_bit(c->key, BTN_TRIGGER) || input_bit(c->key, BTN_A))) {
            kinds |= INPUT_JOYSTICK;
        }
    }
    if (input_bit(c->ev, EV_REL) && input_bit(c->rel, REL_X) && input_bit(c->rel, REL_Y) &&
        has_keys && input_bit(c->key, BTN_LEFT)) {
        kinds |= INPUT_MOUSE;
    }
    if (has_keys && input_bit(c->key, KEY_Q) && input_bit(c->key, KEY_A) &&
        input_bit(c->key, KEY_Z) && input_bit(c->key, KEY_SPACE) && input_bit(c->key, KEY_ENTER)) {
        kinds |= INPUT_KEYBOARD;
    }
    return kinds;
}

#endif
