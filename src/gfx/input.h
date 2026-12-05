#ifndef WINLINUX_GFX_INPUT_H
#define WINLINUX_GFX_INPUT_H

#include "keymap.h"

#include <linux/input.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GFX_INPUT_MAX_DEVS 32
#define GFX_INPUT_QUEUE_CAP 256

enum gfx_input_event_type {
    GFX_INPUT_NONE = 0,
    GFX_INPUT_KEY = 1,
    GFX_INPUT_POINTER_MOTION = 2,
    GFX_INPUT_POINTER_ABS = 3,
    GFX_INPUT_POINTER_BUTTON = 4,
    GFX_INPUT_POINTER_SCROLL = 5,
};

struct gfx_input_event {
    enum gfx_input_event_type type;
    uint64_t time_us;
    uint16_t code;       /* Linux KEY_* or BTN_* */
    int32_t value;       /* 0=release, 1=press, 2=repeat */
    uint32_t modifiers;  /* Active GFX_MOD_* bitmask */
    uint32_t codepoint;  /* Unicode scalar value for KEY events (0 if none) */
    char utf8[8];        /* NUL-terminated UTF-8 string for KEY events */
    int32_t dx;          /* Relative X delta or horizontal scroll */
    int32_t dy;          /* Relative Y delta or vertical scroll */
    int32_t x;           /* Screen-mapped absolute X (for POINTER_ABS) */
    int32_t y;           /* Screen-mapped absolute Y (for POINTER_ABS) */
    uint32_t abs_x_norm; /* Normalized [0..65535] absolute X */
    uint32_t abs_y_norm; /* Normalized [0..65535] absolute Y */
};

struct gfx_input_dev {
    int fd;
    int kinds; /* INPUT_KEYBOARD | INPUT_MOUSE | INPUT_TOUCHPAD | ... */
    char path[64];
    char name[128];

    int has_abs;
    int32_t abs_min_x;
    int32_t abs_max_x;
    int32_t abs_min_y;
    int32_t abs_max_y;

    /* Per-SYN_REPORT pending accumulators. */
    int32_t rel_x;
    int32_t rel_y;
    int32_t scroll_x;
    int32_t scroll_y;
    int32_t abs_x;
    int32_t abs_y;
    int abs_dirty;

    /* Touchpad single-finger relative delta state. */
    int touch_down;
    int touch_have_prev;
    int32_t touch_prev_x;
    int32_t touch_prev_y;
    int32_t touch_cur_x;
    int32_t touch_cur_y;
    int touch_moved;
};

struct gfx_input {
    struct gfx_input_dev devs[GFX_INPUT_MAX_DEVS];
    size_t dev_count;
    struct gfx_keymap keymap;
    int hotplug_fd;
    int32_t screen_w;
    int32_t screen_h;

    struct gfx_input_event queue[GFX_INPUT_QUEUE_CAP];
    size_t q_head;
    size_t q_count;
};

/* Initializes an empty input context without opening /dev/input (for host tests). */
void gfx_input_init_empty(struct gfx_input *in, int32_t screen_w, int32_t screen_h);

/* Scans /dev/input/event*, opens keyboards/mice/touchpads, loads keymap, and starts hotplug. */
int gfx_input_init(struct gfx_input *in, const char *keymap_name, int32_t screen_w,
                   int32_t screen_h);

/* Updates the screen resolution used to scale absolute pointer coordinates. */
void gfx_input_set_screen_size(struct gfx_input *in, int32_t screen_w, int32_t screen_h);

/* Changes the active keyboard layout (name like "us"/"es"/"latam" or file path). */
int gfx_input_set_keymap(struct gfx_input *in, const char *keymap_name);

/* Scales an EV_ABS axis value from [min_v..max_v] into [0..range-1] (clamped). */
int32_t gfx_input_scale_abs(int32_t val, int32_t min_v, int32_t max_v, int32_t range);

/* Feeds one raw Linux evdev event from dev into the normalizer and event queue. */
void gfx_input_feed_raw(struct gfx_input *in, struct gfx_input_dev *dev,
                        const struct input_event *ev);

/* Polls all open evdev devices and hotplug netlink for up to timeout_ms.
 * Returns the number of events currently queued (>= 0), or -1 on error.
 */
int gfx_input_poll(struct gfx_input *in, int timeout_ms);

/* Pops the next normalized event into *out. Returns 1 if an event was returned, 0 if empty. */
int gfx_input_next(struct gfx_input *in, struct gfx_input_event *out);

/* Closes all evdev device descriptors and the hotplug socket. */
void gfx_input_close(struct gfx_input *in);

/* Re-opens evdev devices and hotplug netlink after gfx_input_close(), keeping the keymap. */
void gfx_input_reopen(struct gfx_input *in);

#ifdef __cplusplus
}
#endif

#endif
