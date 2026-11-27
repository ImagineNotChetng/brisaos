#ifndef WINLINUX_GFX_KEYMAP_H
#define WINLINUX_GFX_KEYMAP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GFX_KEYMAP_MAX_KEYS 128
#define GFX_KEYMAP_DIR "/usr/share/keymaps"
#define GFX_KEYMAP_CONF "/etc/keymap"

enum {
    GFX_MOD_SHIFT = 1u << 0,
    GFX_MOD_CTRL = 1u << 1,
    GFX_MOD_ALT = 1u << 2,
    GFX_MOD_ALTGR = 1u << 3,
    GFX_MOD_SUPER = 1u << 4,
    GFX_MOD_CAPS = 1u << 5,
    GFX_MOD_NUM = 1u << 6,
};

enum gfx_dead_key {
    GFX_DEAD_NONE = 0,
    GFX_DEAD_GRAVE = 1,
    GFX_DEAD_ACUTE = 2,
    GFX_DEAD_CIRCUMFLEX = 3,
    GFX_DEAD_TILDE = 4,
    GFX_DEAD_DIAERESIS = 5,
    GFX_DEAD_CEDILLA = 6,
};

struct gfx_keymap_cell {
    uint32_t cp;
    uint8_t dead;
};

struct gfx_keymap {
    struct gfx_keymap_cell map[GFX_KEYMAP_MAX_KEYS][3]; /* plain, shift, altgr */
    uint32_t modifiers;
    uint8_t lshift;
    uint8_t rshift;
    uint8_t lctrl;
    uint8_t rctrl;
    uint8_t lalt;
    uint8_t ralt;
    uint8_t lsuper;
    uint8_t rsuper;
    uint8_t caps_lock;
    uint8_t num_lock;
    uint8_t pending_dead;
    char name[64];
};

/* Initializes a keymap to empty state (clearing modifiers and pending dead keys). */
void gfx_keymap_init(struct gfx_keymap *km);

/* Loads a WinLinux keymap (.map) file into km. Returns 0 on success, -1 on error. */
int gfx_keymap_load_file(struct gfx_keymap *km, const char *path);

/* Loads a keymap by name ("us", "es", "latam"), file path, or NULL for /etc/keymap. */
int gfx_keymap_load_name(struct gfx_keymap *km, const char *name);

/* Encodes a Unicode scalar value to UTF-8 (NUL-terminated). Returns byte length (0 if invalid). */
size_t gfx_utf8_encode(uint32_t cp, char out[8]);

/* Processes an evdev key event (value: 0=release, 1=press, 2=repeat).
 * Updates modifier/dead-key state and writes translated codepoint, UTF-8 text, and active
 * modifier mask. Returns 1 if text/codepoint was produced, 0 otherwise.
 */
int gfx_keymap_feed_key(struct gfx_keymap *km, uint16_t keycode, int32_t value, uint32_t *out_cp,
                        char out_utf8[8], uint32_t *out_mods);

#ifdef __cplusplus
}
#endif

#endif
