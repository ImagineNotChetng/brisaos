#define _GNU_SOURCE

#include "keymap.h"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct {
    const char *name;
    uint8_t dead;
    uint32_t standalone_cp;
} dead_table[] = {
    {"dead_grave", GFX_DEAD_GRAVE, '`'},
    {"dead_acute", GFX_DEAD_ACUTE, 0x00b4u},       /* ´ */
    {"dead_circumflex", GFX_DEAD_CIRCUMFLEX, '^'},
    {"dead_tilde", GFX_DEAD_TILDE, '~'},
    {"dead_diaeresis", GFX_DEAD_DIAERESIS, 0x00a8u}, /* ¨ */
    {"dead_cedilla", GFX_DEAD_CEDILLA, 0x00b8u},     /* ¸ */
};

static const struct {
    uint8_t dead;
    uint32_t base;
    uint32_t composed;
} dead_compose[] = {
    /* Acute (´) */
    {GFX_DEAD_ACUTE, 'a', 0x00e1u}, {GFX_DEAD_ACUTE, 'e', 0x00e9u}, {GFX_DEAD_ACUTE, 'i', 0x00edu},
    {GFX_DEAD_ACUTE, 'o', 0x00f3u}, {GFX_DEAD_ACUTE, 'u', 0x00fau}, {GFX_DEAD_ACUTE, 'y', 0x00fdu},
    {GFX_DEAD_ACUTE, 'A', 0x00c1u}, {GFX_DEAD_ACUTE, 'E', 0x00c9u}, {GFX_DEAD_ACUTE, 'I', 0x00cdu},
    {GFX_DEAD_ACUTE, 'O', 0x00d3u}, {GFX_DEAD_ACUTE, 'U', 0x00dau}, {GFX_DEAD_ACUTE, 'Y', 0x00ddu},
    {GFX_DEAD_ACUTE, 'c', 0x00e7u}, {GFX_DEAD_ACUTE, 'C', 0x00c7u},
    /* Grave (`) */
    {GFX_DEAD_GRAVE, 'a', 0x00e0u}, {GFX_DEAD_GRAVE, 'e', 0x00e8u}, {GFX_DEAD_GRAVE, 'i', 0x00ecu},
    {GFX_DEAD_GRAVE, 'o', 0x00f2u}, {GFX_DEAD_GRAVE, 'u', 0x00f9u},
    {GFX_DEAD_GRAVE, 'A', 0x00c0u}, {GFX_DEAD_GRAVE, 'E', 0x00c8u}, {GFX_DEAD_GRAVE, 'I', 0x00ccu},
    {GFX_DEAD_GRAVE, 'O', 0x00d2u}, {GFX_DEAD_GRAVE, 'U', 0x00d9u},
    /* Circumflex (^) */
    {GFX_DEAD_CIRCUMFLEX, 'a', 0x00e2u}, {GFX_DEAD_CIRCUMFLEX, 'e', 0x00eau},
    {GFX_DEAD_CIRCUMFLEX, 'i', 0x00eeu}, {GFX_DEAD_CIRCUMFLEX, 'o', 0x00f4u},
    {GFX_DEAD_CIRCUMFLEX, 'u', 0x00fbu}, {GFX_DEAD_CIRCUMFLEX, 'A', 0x00c2u},
    {GFX_DEAD_CIRCUMFLEX, 'E', 0x00cau}, {GFX_DEAD_CIRCUMFLEX, 'I', 0x00ceu},
    {GFX_DEAD_CIRCUMFLEX, 'O', 0x00d4u}, {GFX_DEAD_CIRCUMFLEX, 'U', 0x00dbu},
    /* Tilde (~) */
    {GFX_DEAD_TILDE, 'a', 0x00e3u}, {GFX_DEAD_TILDE, 'n', 0x00f1u}, {GFX_DEAD_TILDE, 'o', 0x00f5u},
    {GFX_DEAD_TILDE, 'A', 0x00c3u}, {GFX_DEAD_TILDE, 'N', 0x00d1u}, {GFX_DEAD_TILDE, 'O', 0x00d5u},
    /* Diaeresis (¨) */
    {GFX_DEAD_DIAERESIS, 'a', 0x00e4u}, {GFX_DEAD_DIAERESIS, 'e', 0x00ebu},
    {GFX_DEAD_DIAERESIS, 'i', 0x00efu}, {GFX_DEAD_DIAERESIS, 'o', 0x00f6u},
    {GFX_DEAD_DIAERESIS, 'u', 0x00fcu}, {GFX_DEAD_DIAERESIS, 'y', 0x00ffu},
    {GFX_DEAD_DIAERESIS, 'A', 0x00c4u}, {GFX_DEAD_DIAERESIS, 'E', 0x00cbu},
    {GFX_DEAD_DIAERESIS, 'I', 0x00cfu}, {GFX_DEAD_DIAERESIS, 'O', 0x00d6u},
    {GFX_DEAD_DIAERESIS, 'U', 0x00dcu}, {GFX_DEAD_DIAERESIS, 'Y', 0x0178u},
    /* Cedilla (¸) */
    {GFX_DEAD_CEDILLA, 'c', 0x00e7u}, {GFX_DEAD_CEDILLA, 'C', 0x00c7u},
};

/* Decodes a single UTF-8 character from a NUL-terminated token. Returns -1 if invalid. */
static long decode_one_utf8(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    long cp;
    int extra;
    if (p[0] < 0x80u) {
        cp = p[0];
        extra = 0;
    } else if ((p[0] & 0xe0u) == 0xc0u) {
        cp = p[0] & 0x1fu;
        extra = 1;
    } else if ((p[0] & 0xf0u) == 0xe0u) {
        cp = p[0] & 0x0fu;
        extra = 2;
    } else if ((p[0] & 0xf8u) == 0xf0u) {
        cp = p[0] & 0x07u;
        extra = 3;
    } else {
        return -1;
    }
    for (int i = 1; i <= extra; i++) {
        if ((p[i] & 0xc0u) != 0x80u) {
            return -1;
        }
        cp = (cp << 6) | (p[i] & 0x3fu);
    }
    if (p[extra + 1] != '\0') {
        return -1;
    }
    return cp;
}

static int is_caps_letter(uint32_t cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
           (cp >= 0x00c0u && cp <= 0x00ffu && cp != 0x00d7u && cp != 0x00f7u);
}

static uint32_t dead_standalone_cp(uint8_t dead) {
    for (size_t i = 0; i < sizeof(dead_table) / sizeof(dead_table[0]); i++) {
        if (dead_table[i].dead == dead) {
            return dead_table[i].standalone_cp;
        }
    }
    return 0;
}

static uint32_t compose_dead(uint8_t dead, uint32_t base) {
    for (size_t i = 0; i < sizeof(dead_compose) / sizeof(dead_compose[0]); i++) {
        if (dead_compose[i].dead == dead && dead_compose[i].base == base) {
            return dead_compose[i].composed;
        }
    }
    return 0;
}

static int parse_token(const char *tok, struct gfx_keymap_cell *out) {
    out->cp = 0;
    out->dead = GFX_DEAD_NONE;
    if (strcmp(tok, "none") == 0) {
        return 0;
    }
    for (size_t i = 0; i < sizeof(dead_table) / sizeof(dead_table[0]); i++) {
        if (strcmp(tok, dead_table[i].name) == 0) {
            out->dead = dead_table[i].dead;
            return 0;
        }
    }
    long cp = -1;
    if (strncmp(tok, "U+", 2) == 0) {
        char *end = NULL;
        cp = strtol(tok + 2, &end, 16);
        if (!end || *end != '\0') {
            return -1;
        }
    } else {
        cp = decode_one_utf8(tok);
    }
    if (cp < 0x20 || cp == 0x7f || cp > 0x10ffff) {
        return -1;
    }
    out->cp = (uint32_t)cp;
    return 0;
}

void gfx_keymap_init(struct gfx_keymap *km) {
    if (!km) {
        return;
    }
    memset(km, 0, sizeof(*km));
    snprintf(km->name, sizeof(km->name), "empty");
}

int gfx_keymap_load_file(struct gfx_keymap *km, const char *path) {
    if (!km || !path) {
        return -1;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return -1;
    }

    struct gfx_keymap_cell table[GFX_KEYMAP_MAX_KEYS][3];
    memset(table, 0, sizeof(table));

    char line[256];
    int err = 0;
    int entries = 0;
    while (!err && fgets(line, sizeof(line), f)) {
        char *save = NULL;
        char *tok = strtok_r(line, " \t\r\n", &save);
        if (!tok || tok[0] == '#') {
            continue;
        }
        char *end = NULL;
        long code = strtol(tok, &end, 10);
        if (!end || *end != '\0' || code < 1 || code >= GFX_KEYMAP_MAX_KEYS) {
            err = 1;
            break;
        }
        int col = 0;
        while ((tok = strtok_r(NULL, " \t\r\n", &save)) != NULL) {
            if (col >= 3 || parse_token(tok, &table[code][col]) < 0) {
                err = 1;
                break;
            }
            col++;
        }
        if (col != 3) {
            err = 1;
            break;
        }
        entries++;
    }
    fclose(f);
    if (err || entries == 0) {
        return -1;
    }

    memcpy(km->map, table, sizeof(km->map));
    km->pending_dead = GFX_DEAD_NONE;

    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    snprintf(km->name, sizeof(km->name), "%s", base);
    size_t nlen = strlen(km->name);
    if (nlen > 4 && strcmp(km->name + nlen - 4, ".map") == 0) {
        km->name[nlen - 4] = '\0';
    }
    return 0;
}

int gfx_keymap_load_name(struct gfx_keymap *km, const char *name) {
    if (!km) {
        return -1;
    }
    char chosen[64];
    if (name && name[0] != '\0') {
        snprintf(chosen, sizeof(chosen), "%s", name);
    } else {
        FILE *f = fopen(GFX_KEYMAP_CONF, "r");
        if (f && fgets(chosen, (int)sizeof(chosen), f)) {
            fclose(f);
            chosen[strcspn(chosen, " \t\r\n")] = '\0';
            if (chosen[0] == '\0') {
                snprintf(chosen, sizeof(chosen), "us");
            }
        } else {
            if (f) {
                fclose(f);
            }
            snprintf(chosen, sizeof(chosen), "us");
        }
    }

    char path[300];
    if (strchr(chosen, '/')) {
        snprintf(path, sizeof(path), "%s", chosen);
    } else {
        snprintf(path, sizeof(path), "%s/%s.map", GFX_KEYMAP_DIR, chosen);
    }
    return gfx_keymap_load_file(km, path);
}

size_t gfx_utf8_encode(uint32_t cp, char out[8]) {
    if (!out) {
        return 0;
    }
    out[0] = '\0';
    if (cp == 0 || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) {
        return 0;
    }
    if (cp < 0x80u) {
        out[0] = (char)cp;
        out[1] = '\0';
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xc0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3fu));
        out[2] = '\0';
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xe0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3fu));
        out[2] = (char)(0x80u | (cp & 0x3fu));
        out[3] = '\0';
        return 3;
    }
    out[0] = (char)(0xf0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3fu));
    out[3] = (char)(0x80u | (cp & 0x3fu));
    out[4] = '\0';
    return 4;
}

static void refresh_mod_mask(struct gfx_keymap *km) {
    uint32_t m = 0;
    if (km->lshift || km->rshift) m |= GFX_MOD_SHIFT;
    if (km->lctrl || km->rctrl) m |= GFX_MOD_CTRL;
    if (km->lalt) m |= GFX_MOD_ALT;
    if (km->ralt) m |= GFX_MOD_ALTGR;
    if (km->lsuper || km->rsuper) m |= GFX_MOD_SUPER;
    if (km->caps_lock) m |= GFX_MOD_CAPS;
    if (km->num_lock) m |= GFX_MOD_NUM;
    km->modifiers = m;
}

static int update_modifier_key(struct gfx_keymap *km, uint16_t keycode, int32_t value) {
    uint8_t down = (value != 0) ? 1u : 0u;
    switch (keycode) {
    case KEY_LEFTSHIFT:
        km->lshift = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_RIGHTSHIFT:
        km->rshift = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_LEFTCTRL:
        km->lctrl = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_RIGHTCTRL:
        km->rctrl = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_LEFTALT:
        km->lalt = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_RIGHTALT:
        km->ralt = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_LEFTMETA:
        km->lsuper = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_RIGHTMETA:
        km->rsuper = down;
        refresh_mod_mask(km);
        return 1;
    case KEY_CAPSLOCK:
        if (value == 1) {
            km->caps_lock = !km->caps_lock;
            refresh_mod_mask(km);
        }
        return 1;
    case KEY_NUMLOCK:
        if (value == 1) {
            km->num_lock = !km->num_lock;
            refresh_mod_mask(km);
        }
        return 1;
    default:
        return 0;
    }
}

static uint32_t special_key_cp(uint16_t keycode, int num_lock) {
    switch (keycode) {
    case KEY_SPACE:
        return ' ';
    case KEY_TAB:
        return '\t';
    case KEY_ENTER:
    case KEY_KPENTER:
        return '\n';
    case KEY_BACKSPACE:
        return '\b';
    case KEY_ESC:
        return 0x1bu;
    case KEY_KPSLASH:
        return '/';
    case KEY_KPASTERISK:
        return '*';
    case KEY_KPMINUS:
        return '-';
    case KEY_KPPLUS:
        return '+';
    default:
        break;
    }
    if (!num_lock) {
        return 0;
    }
    switch (keycode) {
    case KEY_KP0: return '0';
    case KEY_KP1: return '1';
    case KEY_KP2: return '2';
    case KEY_KP3: return '3';
    case KEY_KP4: return '4';
    case KEY_KP5: return '5';
    case KEY_KP6: return '6';
    case KEY_KP7: return '7';
    case KEY_KP8: return '8';
    case KEY_KP9: return '9';
    case KEY_KPDOT: return '.';
    default: return 0;
    }
}

int gfx_keymap_feed_key(struct gfx_keymap *km, uint16_t keycode, int32_t value, uint32_t *out_cp,
                        char out_utf8[8], uint32_t *out_mods) {
    if (out_cp) {
        *out_cp = 0;
    }
    if (out_utf8) {
        out_utf8[0] = '\0';
    }
    if (!km) {
        if (out_mods) {
            *out_mods = 0;
        }
        return 0;
    }

    if (update_modifier_key(km, keycode, value)) {
        if (out_mods) {
            *out_mods = km->modifiers;
        }
        return 0;
    }

    if (out_mods) {
        *out_mods = km->modifiers;
    }

    /* Key releases do not generate characters. */
    if (value == 0) {
        return 0;
    }

    /* Suppress text output when shortcut modifiers (Ctrl, Alt, Super) are held. */
    if ((km->modifiers & (GFX_MOD_CTRL | GFX_MOD_ALT | GFX_MOD_SUPER)) != 0) {
        return 0;
    }

    struct gfx_keymap_cell cell = {0, GFX_DEAD_NONE};
    if (keycode < GFX_KEYMAP_MAX_KEYS) {
        if ((km->modifiers & GFX_MOD_ALTGR) != 0 &&
            (km->map[keycode][2].cp != 0 || km->map[keycode][2].dead != GFX_DEAD_NONE)) {
            cell = km->map[keycode][2];
        } else {
            int shift = (km->modifiers & GFX_MOD_SHIFT) != 0;
            int caps = (km->modifiers & GFX_MOD_CAPS) != 0;
            if (caps && is_caps_letter(km->map[keycode][0].cp)) {
                shift = !shift;
            }
            cell = km->map[keycode][shift ? 1 : 0];
            if (cell.cp == 0 && cell.dead == GFX_DEAD_NONE && shift) {
                cell = km->map[keycode][0];
            }
        }
    }

    if (cell.dead != GFX_DEAD_NONE) {
        if (km->pending_dead == cell.dead) {
            uint32_t standalone = dead_standalone_cp(cell.dead);
            km->pending_dead = GFX_DEAD_NONE;
            if (standalone != 0) {
                if (out_cp) *out_cp = standalone;
                if (out_utf8) gfx_utf8_encode(standalone, out_utf8);
                return 1;
            }
            return 0;
        }
        km->pending_dead = cell.dead;
        return 0;
    }

    uint32_t cp = cell.cp;
    if (cp == 0) {
        cp = special_key_cp(keycode, km->num_lock);
    }
    if (cp == 0) {
        return 0;
    }

    if (km->pending_dead != GFX_DEAD_NONE) {
        uint8_t dead = km->pending_dead;
        km->pending_dead = GFX_DEAD_NONE;
        if (cp == ' ') {
            uint32_t standalone = dead_standalone_cp(dead);
            if (standalone != 0) {
                if (out_cp) *out_cp = standalone;
                if (out_utf8) gfx_utf8_encode(standalone, out_utf8);
                return 1;
            }
            return 0;
        }
        uint32_t composed = compose_dead(dead, cp);
        if (composed != 0) {
            if (out_cp) *out_cp = composed;
            if (out_utf8) gfx_utf8_encode(composed, out_utf8);
            return 1;
        }
        /* Non-composable sequence: emit standalone accent followed by the typed character. */
        if (out_utf8) {
            char a[8], b[8];
            size_t na = gfx_utf8_encode(dead_standalone_cp(dead), a);
            size_t nb = gfx_utf8_encode(cp, b);
            if (na + nb < 8) {
                memcpy(out_utf8, a, na);
                memcpy(out_utf8 + na, b, nb);
                out_utf8[na + nb] = '\0';
            } else {
                gfx_utf8_encode(cp, out_utf8);
            }
        }
        if (out_cp) *out_cp = cp;
        return 1;
    }

    if (out_cp) {
        *out_cp = cp;
    }
    if (out_utf8) {
        gfx_utf8_encode(cp, out_utf8);
    }
    return 1;
}
