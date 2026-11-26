#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/keyboard.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define KEYMAP_DIR "/usr/share/keymaps"
#define KEYMAP_CONF "/etc/keymap"
#define CONSOLE "/dev/tty0"
#define NUM_COLUMNS 3 /* plain, shift, altgr */
#define MAX_KEYS 128

/* Kernel keymap tables for each column (modifier combinations). */
static const unsigned char column_table[NUM_COLUMNS] = {K_NORMTAB, K_SHIFTTAB, K_ALTTAB};

static const struct {
    const char *name;
    unsigned short value;
} dead_keys[] = {
    {"dead_grave", K_DGRAVE},     {"dead_acute", K_DACUTE},       {"dead_circumflex", K_DCIRCM},
    {"dead_tilde", K_DTILDE},     {"dead_diaeresis", K_DDIERE},   {"dead_cedilla", K_DCEDIL},
};

struct key_entry {
    int keycode;
    unsigned short value[NUM_COLUMNS];
};

/* Decodes one UTF-8 character; returns the code point, or -1 if s is not exactly one char. */
static long decode_utf8(const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    long cp;
    int extra;
    if (p[0] < 0x80) {
        cp = p[0];
        extra = 0;
    } else if ((p[0] & 0xE0) == 0xC0) {
        cp = p[0] & 0x1F;
        extra = 1;
    } else if ((p[0] & 0xF0) == 0xE0) {
        cp = p[0] & 0x0F;
        extra = 2;
    } else {
        return -1;
    }
    for (int i = 1; i <= extra; i++) {
        if ((p[i] & 0xC0) != 0x80) {
            return -1;
        }
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    return p[extra + 1] == '\0' ? cp : -1;
}

/* Returns 1 for characters that Caps Lock should affect (ASCII and Latin-1 letters). */
static int is_letter(long cp) {
    return (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') ||
           (cp >= 0xC0 && cp <= 0xFF && cp != 0xD7 && cp != 0xF7);
}

/* Converts a symbol token to a kernel keymap value. Returns 0 on success, -1 on error. */
static int parse_symbol(const char *tok, unsigned short *out) {
    if (strcmp(tok, "none") == 0) {
        *out = K_HOLE;
        return 0;
    }
    for (size_t i = 0; i < sizeof(dead_keys) / sizeof(dead_keys[0]); i++) {
        if (strcmp(tok, dead_keys[i].name) == 0) {
            *out = dead_keys[i].value;
            return 0;
        }
    }
    long cp = -1;
    if (strncmp(tok, "U+", 2) == 0) {
        char *end;
        cp = strtol(tok + 2, &end, 16);
        if (*end != '\0') {
            return -1;
        }
    } else {
        cp = decode_utf8(tok);
    }
    if (cp < 0x20 || cp == 0x7F || cp > 0xFFFF) {
        return -1;
    }
    if (cp <= 0xFF) {
        *out = (unsigned short)K(is_letter(cp) ? KT_LETTER : KT_LATIN, cp);
        return 0;
    }
    /* Above Latin-1 the kernel takes the code point itself, which must not look like a
     * (type, value) pair, i.e. it must be >= 0x1000 (true for the Euro sign U+20AC). */
    if (cp < 0x1000) {
        return -1;
    }
    *out = (unsigned short)cp;
    return 0;
}

/* Parses a keymap file. Returns the number of entries, or -1 on error (message printed). */
static int parse_keymap(const char *path, struct key_entry *keys, int max_keys) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "loadkeys: cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }
    char line[256];
    int count = 0, lineno = 0, err = 0;
    while (!err && fgets(line, sizeof(line), f)) {
        lineno++;
        char *save = NULL;
        char *tok = strtok_r(line, " \t\r\n", &save);
        if (!tok || tok[0] == '#') {
            continue;
        }
        char *end;
        long code = strtol(tok, &end, 10);
        if (strcmp(tok, "keycode") == 0 || *end != '\0') {
            err = 1;
        } else if (code < 1 || code >= NR_KEYS || count >= max_keys) {
            err = 1;
        } else {
            keys[count].keycode = (int)code;
            int col = 0;
            while (!err && (tok = strtok_r(NULL, " \t\r\n", &save)) != NULL) {
                if (col >= NUM_COLUMNS || parse_symbol(tok, &keys[count].value[col]) < 0) {
                    err = 1;
                }
                col++;
            }
            if (col != NUM_COLUMNS) {
                err = 1;
            }
            count++;
        }
        if (err) {
            fprintf(stderr, "loadkeys: %s:%d: invalid line\n", path, lineno);
        }
    }
    fclose(f);
    return err ? -1 : count;
}

/* Prints a keymap value in the file syntax: a character, a dead key name or "none"
 * (other kernel actions, e.g. Escape or Shift, as 0xNNNN).
 */
static void print_symbol(unsigned short v) {
    if (v == K_HOLE || v == K_NOSUCHMAP) {
        fputs("none", stdout);
        return;
    }
    for (size_t i = 0; i < sizeof(dead_keys) / sizeof(dead_keys[0]); i++) {
        if (v == dead_keys[i].value) {
            fputs(dead_keys[i].name, stdout);
            return;
        }
    }
    unsigned int type = KTYP(v);
    unsigned int cp = (type == KT_LATIN || type == KT_LETTER) ? KVAL(v) : v;
    if ((type != KT_LATIN && type != KT_LETTER && v < 0x1000) || cp < 0x20 || cp == 0x7F) {
        printf("0x%04x", v);
    } else if (cp < 0x80) {
        putchar((int)cp);
    } else if (cp < 0x800) {
        putchar((int)(0xC0 | (cp >> 6)));
        putchar((int)(0x80 | (cp & 0x3F)));
    } else {
        putchar((int)(0xE0 | (cp >> 12)));
        putchar((int)(0x80 | ((cp >> 6) & 0x3F)));
        putchar((int)(0x80 | (cp & 0x3F)));
    }
}

/* Prints one key line in the file syntax. */
static void print_key(int keycode, const unsigned short value[NUM_COLUMNS]) {
    printf("%d", keycode);
    for (int c = 0; c < NUM_COLUMNS; c++) {
        putchar(' ');
        print_symbol(value[c]);
    }
    putchar('\n');
}

/* Resolves a keymap name ("es") or path ("./es.map") to a file path. */
static void keymap_path(const char *name, char *out, size_t out_sz) {
    if (strchr(name, '/')) {
        snprintf(out, out_sz, "%s", name);
    } else {
        snprintf(out, out_sz, "%s/%s.map", KEYMAP_DIR, name);
    }
}

/* Reads the default keymap name from /etc/keymap. Returns 0 on success. */
static int default_keymap(char *out, size_t out_sz) {
    FILE *f = fopen(KEYMAP_CONF, "r");
    if (!f) {
        fprintf(stderr, "loadkeys: cannot open %s: %s\n", KEYMAP_CONF, strerror(errno));
        return -1;
    }
    int ok = fgets(out, (int)out_sz, f) != NULL;
    fclose(f);
    out[strcspn(out, " \t\r\n")] = '\0';
    return ok && out[0] != '\0' ? 0 : -1;
}

int main(int argc, char **argv) {
    int test_only = 0, dump_keycode = -1;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "-t") == 0) {
            test_only = 1;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            dump_keycode = atoi(argv[++i]);
        } else {
            fprintf(stderr, "Usage: loadkeys [-t] [NAME|FILE]\n       loadkeys -d KEYCODE\n");
            return 1;
        }
    }

    if (dump_keycode >= 0) {
        if (dump_keycode < 1 || dump_keycode >= NR_KEYS) {
            fprintf(stderr, "loadkeys: invalid keycode %d\n", dump_keycode);
            return 1;
        }
        int fd = open(CONSOLE, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            fprintf(stderr, "loadkeys: cannot open %s: %s\n", CONSOLE, strerror(errno));
            return 1;
        }
        unsigned short value[NUM_COLUMNS];
        for (int c = 0; c < NUM_COLUMNS; c++) {
            struct kbentry e = {.kb_table = column_table[c], .kb_index = (unsigned char)dump_keycode};
            if (ioctl(fd, KDGKBENT, &e) < 0) {
                fprintf(stderr, "loadkeys: KDGKBENT failed: %s\n", strerror(errno));
                close(fd);
                return 1;
            }
            value[c] = e.kb_value;
        }
        close(fd);
        print_key(dump_keycode, value);
        return 0;
    }

    char name[64], path[300];
    if (i < argc) {
        snprintf(name, sizeof(name), "%s", argv[i]);
    } else if (default_keymap(name, sizeof(name)) < 0) {
        return 1;
    }
    keymap_path(name, path, sizeof(path));

    struct key_entry keys[MAX_KEYS];
    int count = parse_keymap(path, keys, MAX_KEYS);
    if (count < 0) {
        return 1;
    }
    if (test_only) {
        for (int k = 0; k < count; k++) {
            print_key(keys[k].keycode, keys[k].value);
        }
        return 0;
    }

    int fd = open(CONSOLE, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "loadkeys: cannot open %s: %s\n", CONSOLE, strerror(errno));
        return 1;
    }
    for (int k = 0; k < count; k++) {
        for (int c = 0; c < NUM_COLUMNS; c++) {
            struct kbentry e = {.kb_table = column_table[c],
                                .kb_index = (unsigned char)keys[k].keycode,
                                .kb_value = keys[k].value[c]};
            if (ioctl(fd, KDSKBENT, &e) < 0) {
                fprintf(stderr, "loadkeys: KDSKBENT keycode %d failed: %s\n", keys[k].keycode,
                        strerror(errno));
                close(fd);
                return 1;
            }
        }
    }
    close(fd);
    printf("[OK] Loaded keymap '%s' (%d keys)\n", name, count);
    return 0;
}
