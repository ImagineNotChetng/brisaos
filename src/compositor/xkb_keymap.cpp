#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "xkb_keymap.hpp"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

namespace comp {

namespace {

struct TextWriter {
    char *buf;
    size_t cap;
    size_t len;
    bool overflow;

    void appendf(const char *fmt, ...) {
        if (overflow || !buf || cap == 0) {
            overflow = true;
            return;
        }
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(buf + len, cap - len, fmt, ap);
        va_end(ap);
        if (n < 0 || static_cast<size_t>(n) >= cap - len) {
            overflow = true;
            return;
        }
        len += static_cast<size_t>(n);
    }
};

const char *dead_keysym_name(uint8_t dead) {
    switch (dead) {
    case GFX_DEAD_GRAVE:
        return "dead_grave";
    case GFX_DEAD_ACUTE:
        return "dead_acute";
    case GFX_DEAD_CIRCUMFLEX:
        return "dead_circumflex";
    case GFX_DEAD_TILDE:
        return "dead_tilde";
    case GFX_DEAD_DIAERESIS:
        return "dead_diaeresis";
    case GFX_DEAD_CEDILLA:
        return "dead_cedilla";
    default:
        return nullptr;
    }
}

/* Formats one gfx_keymap_cell as an XKB keysym token (ASCII name, dead_*, or UXXXX). */
void format_cell_keysym(const struct gfx_keymap_cell &cell, char out[24]) {
    const char *dead = dead_keysym_name(cell.dead);
    if (dead) {
        snprintf(out, 24, "%s", dead);
        return;
    }
    uint32_t cp = cell.cp;
    if (cp == 0) {
        snprintf(out, 24, "NoSymbol");
        return;
    }
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9')) {
        out[0] = static_cast<char>(cp);
        out[1] = '\0';
        return;
    }
    snprintf(out, 24, "U%04X", static_cast<unsigned>(cp));
}

bool is_alpha_cp(uint32_t cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
           (cp >= 0x00c0u && cp <= 0x00ffu && cp != 0x00d7u && cp != 0x00f7u);
}

struct SpecialKeyDef {
    uint16_t evdev;
    const char *sym;
};

static constexpr SpecialKeyDef SPECIAL_KEYS[] = {
    {KEY_ESC, "Escape"},
    {KEY_BACKSPACE, "BackSpace"},
    {KEY_TAB, "Tab"},
    {KEY_ENTER, "Return"},
    {KEY_SPACE, "space"},
    {KEY_LEFTSHIFT, "Shift_L"},
    {KEY_RIGHTSHIFT, "Shift_R"},
    {KEY_LEFTCTRL, "Control_L"},
    {KEY_RIGHTCTRL, "Control_R"},
    {KEY_LEFTALT, "Alt_L"},
    {KEY_RIGHTALT, "ISO_Level3_Shift"},
    {KEY_LEFTMETA, "Super_L"},
    {KEY_RIGHTMETA, "Super_R"},
    {KEY_CAPSLOCK, "Caps_Lock"},
    {KEY_NUMLOCK, "Num_Lock"},
    {KEY_SCROLLLOCK, "Scroll_Lock"},
    {KEY_F1, "F1"},
    {KEY_F2, "F2"},
    {KEY_F3, "F3"},
    {KEY_F4, "F4"},
    {KEY_F5, "F5"},
    {KEY_F6, "F6"},
    {KEY_F7, "F7"},
    {KEY_F8, "F8"},
    {KEY_F9, "F9"},
    {KEY_F10, "F10"},
    {KEY_F11, "F11"},
    {KEY_F12, "F12"},
    {KEY_HOME, "Home"},
    {KEY_UP, "Up"},
    {KEY_PAGEUP, "Prior"},
    {KEY_LEFT, "Left"},
    {KEY_RIGHT, "Right"},
    {KEY_END, "End"},
    {KEY_DOWN, "Down"},
    {KEY_PAGEDOWN, "Next"},
    {KEY_INSERT, "Insert"},
    {KEY_DELETE, "Delete"},
    {KEY_KP0, "KP_0"},
    {KEY_KP1, "KP_1"},
    {KEY_KP2, "KP_2"},
    {KEY_KP3, "KP_3"},
    {KEY_KP4, "KP_4"},
    {KEY_KP5, "KP_5"},
    {KEY_KP6, "KP_6"},
    {KEY_KP7, "KP_7"},
    {KEY_KP8, "KP_8"},
    {KEY_KP9, "KP_9"},
    {KEY_KPDOT, "KP_Decimal"},
    {KEY_KPENTER, "KP_Enter"},
    {KEY_KPSLASH, "KP_Divide"},
    {KEY_KPASTERISK, "KP_Multiply"},
    {KEY_KPMINUS, "KP_Subtract"},
    {KEY_KPPLUS, "KP_Add"},
};

bool is_special_evdev(uint16_t code) {
    for (size_t i = 0; i < sizeof(SPECIAL_KEYS) / sizeof(SPECIAL_KEYS[0]); i++) {
        if (SPECIAL_KEYS[i].evdev == code) {
            return true;
        }
    }
    return false;
}

void sanitize_name(const char *src, char out[64]) {
    size_t j = 0;
    if (src) {
        for (size_t i = 0; src[i] != '\0' && j + 1 < 64; i++) {
            char c = src[i];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '_' || c == '-') {
                out[j++] = c;
            }
        }
    }
    if (j == 0) {
        snprintf(out, 64, "us");
    } else {
        out[j] = '\0';
    }
}

} // namespace

size_t generate_xkb_keymap(const struct gfx_keymap *km, char *out_buf, size_t out_cap) {
    if (!out_buf || out_cap == 0) {
        return 0;
    }

    char layout_name[64];
    sanitize_name(km ? km->name : "us", layout_name);

    TextWriter w{out_buf, out_cap, 0, false};
    w.appendf("xkb_keymap {\n");
    w.appendf("xkb_keycodes \"winlinux\" {\n");
    w.appendf("  minimum = 8;\n");
    w.appendf("  maximum = 255;\n");
    for (int code = 1; code < GFX_KEYMAP_MAX_KEYS; code++) {
        w.appendf("  <K%03d> = %d;\n", code, code + 8);
    }
    w.appendf("  indicator 1 = \"Caps Lock\";\n");
    w.appendf("  indicator 2 = \"Num Lock\";\n");
    w.appendf("};\n");

    w.appendf("xkb_types \"winlinux\" {\n");
    w.appendf("  virtual_modifiers LevelThree;\n");
    w.appendf("  type \"ONE_LEVEL\" {\n");
    w.appendf("    modifiers = none;\n");
    w.appendf("    level_name[Level1] = \"Base\";\n");
    w.appendf("  };\n");
    w.appendf("  type \"TWO_LEVEL\" {\n");
    w.appendf("    modifiers = Shift;\n");
    w.appendf("    map[Shift] = Level2;\n");
    w.appendf("    level_name[Level1] = \"Base\";\n");
    w.appendf("    level_name[Level2] = \"Shift\";\n");
    w.appendf("  };\n");
    w.appendf("  type \"ALPHABETIC\" {\n");
    w.appendf("    modifiers = Shift+Lock;\n");
    w.appendf("    map[Shift] = Level2;\n");
    w.appendf("    map[Lock] = Level2;\n");
    w.appendf("    level_name[Level1] = \"Base\";\n");
    w.appendf("    level_name[Level2] = \"Caps\";\n");
    w.appendf("  };\n");
    w.appendf("  type \"FOUR_LEVEL\" {\n");
    w.appendf("    modifiers = Shift+LevelThree;\n");
    w.appendf("    map[Shift] = Level2;\n");
    w.appendf("    map[LevelThree] = Level3;\n");
    w.appendf("    map[Shift+LevelThree] = Level4;\n");
    w.appendf("    level_name[Level1] = \"Base\";\n");
    w.appendf("    level_name[Level2] = \"Shift\";\n");
    w.appendf("    level_name[Level3] = \"Alt Base\";\n");
    w.appendf("    level_name[Level4] = \"Shift Alt\";\n");
    w.appendf("  };\n");
    w.appendf("  type \"FOUR_LEVEL_ALPHABETIC\" {\n");
    w.appendf("    modifiers = Shift+Lock+LevelThree;\n");
    w.appendf("    map[Shift] = Level2;\n");
    w.appendf("    map[Lock] = Level2;\n");
    w.appendf("    map[LevelThree] = Level3;\n");
    w.appendf("    map[Shift+LevelThree] = Level4;\n");
    w.appendf("    map[Lock+LevelThree] = Level4;\n");
    w.appendf("    level_name[Level1] = \"Base\";\n");
    w.appendf("    level_name[Level2] = \"Shift\";\n");
    w.appendf("    level_name[Level3] = \"Alt Base\";\n");
    w.appendf("    level_name[Level4] = \"Shift Alt\";\n");
    w.appendf("  };\n");
    w.appendf("};\n");

    w.appendf("xkb_compatibility \"winlinux\" {\n");
    w.appendf("  virtual_modifiers LevelThree;\n");
    w.appendf("  interpret Shift_L+AnyOf(all) { action = SetMods(modifiers=Shift); };\n");
    w.appendf("  interpret Shift_R+AnyOf(all) { action = SetMods(modifiers=Shift); };\n");
    w.appendf("  interpret Control_L+AnyOf(all) { action = SetMods(modifiers=Control); };\n");
    w.appendf("  interpret Control_R+AnyOf(all) { action = SetMods(modifiers=Control); };\n");
    w.appendf("  interpret Alt_L+AnyOf(all) { action = SetMods(modifiers=Mod1); };\n");
    w.appendf("  interpret Super_L+AnyOf(all) { action = SetMods(modifiers=Mod4); };\n");
    w.appendf("  interpret Super_R+AnyOf(all) { action = SetMods(modifiers=Mod4); };\n");
    w.appendf("  interpret ISO_Level3_Shift+AnyOf(all) {\n");
    w.appendf("    useModMapMods = level1;\n");
    w.appendf("    virtualModifier = LevelThree;\n");
    w.appendf("    action = SetMods(modifiers=modMapMods);\n");
    w.appendf("  };\n");
    w.appendf("  interpret Caps_Lock+AnyOfOrNone(all) { action = LockMods(modifiers=Lock); };\n");
    w.appendf("  interpret Num_Lock+AnyOfOrNone(all) { action = LockMods(modifiers=Mod2); };\n");
    w.appendf("  interpret Any+AnyOf(all) { action = SetMods(modifiers=modMapMods); };\n");
    w.appendf("};\n");

    w.appendf("xkb_symbols \"winlinux_%s\" {\n", layout_name);
    w.appendf("  name[group1] = \"%s\";\n", layout_name);

    for (size_t i = 0; i < sizeof(SPECIAL_KEYS) / sizeof(SPECIAL_KEYS[0]); i++) {
        w.appendf("  key <K%03u> { type = \"ONE_LEVEL\", [ %s ] };\n",
                  static_cast<unsigned>(SPECIAL_KEYS[i].evdev), SPECIAL_KEYS[i].sym);
    }

    if (km) {
        for (int code = 1; code < GFX_KEYMAP_MAX_KEYS; code++) {
            if (is_special_evdev(static_cast<uint16_t>(code))) {
                continue;
            }
            const struct gfx_keymap_cell &c0 = km->map[code][0];
            const struct gfx_keymap_cell &c1 = km->map[code][1];
            const struct gfx_keymap_cell &c2 = km->map[code][2];
            bool has0 = (c0.cp != 0 || c0.dead != GFX_DEAD_NONE);
            bool has1 = (c1.cp != 0 || c1.dead != GFX_DEAD_NONE);
            bool has2 = (c2.cp != 0 || c2.dead != GFX_DEAD_NONE);
            if (!has0 && !has1 && !has2) {
                continue;
            }

            char s0[24], s1[24], s2[24];
            format_cell_keysym(c0, s0);
            format_cell_keysym(has1 ? c1 : c0, s1);
            format_cell_keysym(c2, s2);
            bool alpha = is_alpha_cp(c0.cp);

            if (has2) {
                w.appendf("  key <K%03d> { type = \"%s\", [ %s, %s, %s, %s ] };\n", code,
                          alpha ? "FOUR_LEVEL_ALPHABETIC" : "FOUR_LEVEL", s0, s1, s2, s2);
            } else {
                w.appendf("  key <K%03d> { type = \"%s\", [ %s, %s ] };\n", code,
                          alpha ? "ALPHABETIC" : "TWO_LEVEL", s0, s1);
            }
        }
    }

    w.appendf("  modifier_map Shift { <K%03u>, <K%03u> };\n", KEY_LEFTSHIFT, KEY_RIGHTSHIFT);
    w.appendf("  modifier_map Lock { <K%03u> };\n", KEY_CAPSLOCK);
    w.appendf("  modifier_map Control { <K%03u>, <K%03u> };\n", KEY_LEFTCTRL, KEY_RIGHTCTRL);
    w.appendf("  modifier_map Mod1 { <K%03u> };\n", KEY_LEFTALT);
    w.appendf("  modifier_map Mod2 { <K%03u> };\n", KEY_NUMLOCK);
    w.appendf("  modifier_map Mod4 { <K%03u>, <K%03u> };\n", KEY_LEFTMETA, KEY_RIGHTMETA);
    w.appendf("  modifier_map Mod5 { <K%03u> };\n", KEY_RIGHTALT);
    w.appendf("};\n");
    w.appendf("};\n");

    return w.overflow ? 0 : w.len;
}

int create_xkb_keymap_fd(const struct gfx_keymap *km, uint32_t *out_size) {
    constexpr size_t BUF_CAP = 32768;
    char *buf = static_cast<char *>(malloc(BUF_CAP));
    if (!buf) {
        return -1;
    }
    size_t len = generate_xkb_keymap(km, buf, BUF_CAP);
    if (len == 0) {
        free(buf);
        return -1;
    }
    size_t total = len + 1; /* Include trailing NUL per Wayland wl_keyboard.keymap spec. */

    int fd = memfd_create("winlinux-xkb-keymap", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0) {
        fd = memfd_create("winlinux-xkb-keymap", MFD_CLOEXEC);
    }
    if (fd < 0) {
        free(buf);
        return -1;
    }

    size_t written = 0;
    while (written < total) {
        ssize_t n = write(fd, buf + written, total - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(fd);
            free(buf);
            return -1;
        }
        written += static_cast<size_t>(n);
    }
    free(buf);

    if (lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        return -1;
    }
    /* Best-effort sealing so clients cannot modify the keymap backing file. */
    (void)fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);

    if (out_size) {
        *out_size = static_cast<uint32_t>(total);
    }
    return fd;
}

} // namespace comp
