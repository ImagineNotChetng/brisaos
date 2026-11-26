#define _DEFAULT_SOURCE

#include "input_class.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static const struct {
    unsigned int bit;
    const char *name;
} event_types[] = {
    {EV_KEY, "KEY"}, {EV_REL, "REL"}, {EV_ABS, "ABS"}, {EV_MSC, "MSC"}, {EV_SW, "SW"},
    {EV_LED, "LED"}, {EV_SND, "SND"}, {EV_REP, "REP"}, {EV_FF, "FF"},
};

/* Counts set bits in the first nbits bits of a bitmap. */
static int count_bits(const unsigned long *bits, unsigned int nbits) {
    int n = 0;
    for (unsigned int i = 0; i < nbits; i++) {
        n += input_bit(bits, i);
    }
    return n;
}

/* Reads one device's name and capabilities; returns 0 on success, -1 otherwise. */
static int read_device(const char *path, char *name, size_t name_sz, struct input_caps *c) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "lsinput: cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }
    memset(c, 0, sizeof(*c));
    if (ioctl(fd, EVIOCGNAME(name_sz), name) < 0) {
        snprintf(name, name_sz, "unknown");
    }
    name[name_sz - 1] = '\0';
    int ok = ioctl(fd, EVIOCGBIT(0, sizeof(c->ev)), c->ev) >= 0;
    if (ok) {
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(c->key)), c->key);
        ioctl(fd, EVIOCGBIT(EV_REL, sizeof(c->rel)), c->rel);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(c->abs)), c->abs);
        ioctl(fd, EVIOCGPROP(sizeof(c->prop)), c->prop);
    }
    close(fd);
    return ok ? 0 : -1;
}

/* Formats the kind mask as a comma-separated list ("other" if empty). */
static void format_kinds(int kinds, char *out, size_t out_sz) {
    static const char *const names[] = {"keyboard", "mouse",  "touchpad",
                                        "touchscreen", "tablet", "joystick"};
    out[0] = '\0';
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (kinds & (1 << i)) {
            size_t len = strlen(out);
            snprintf(out + len, out_sz - len, "%s%s", len ? "," : "", names[i]);
        }
    }
    if (out[0] == '\0') {
        snprintf(out, out_sz, "other");
    }
}

/* Sorts event device names numerically (event2 before event10). */
static int cmp_event(const void *a, const void *b) {
    return atoi(*(const char *const *)a + 5) - atoi(*(const char *const *)b + 5);
}

int main(int argc, char **argv) {
    const char *dir = argc > 1 ? argv[1] : "/dev/input";
    DIR *d = opendir(dir);
    if (!d) {
        fprintf(stderr, "lsinput: cannot open %s: %s\n", dir, strerror(errno));
        return 1;
    }
    char *names[256];
    size_t count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < 256) {
        if (strncmp(ent->d_name, "event", 5) == 0) {
            names[count] = strdup(ent->d_name);
            if (names[count]) {
                count++;
            }
        }
    }
    closedir(d);
    qsort(names, count, sizeof(names[0]), cmp_event);

    printf("%-20s %-12s %-36s %s\n", "DEVICE", "TYPE", "NAME", "CAPABILITIES");
    for (size_t i = 0; i < count; i++) {
        char path[512], name[128], kinds[96], caps[160] = "";
        struct input_caps c;
        snprintf(path, sizeof(path), "%s/%s", dir, names[i]);
        free(names[i]);
        if (read_device(path, name, sizeof(name), &c) < 0) {
            continue;
        }
        format_kinds(input_classify(&c), kinds, sizeof(kinds));
        for (size_t t = 0; t < sizeof(event_types) / sizeof(event_types[0]); t++) {
            if (input_bit(c.ev, event_types[t].bit)) {
                size_t len = strlen(caps);
                snprintf(caps + len, sizeof(caps) - len, "%s ", event_types[t].name);
            }
        }
        size_t len = strlen(caps);
        snprintf(caps + len, sizeof(caps) - len, "(keys=%d rel=%d abs=%d)",
                 count_bits(c.key, KEY_CNT), count_bits(c.rel, REL_CNT),
                 count_bits(c.abs, ABS_CNT));
        printf("%-20s %-12s %-36s %s\n", path, kinds, name, caps);
    }
    return 0;
}
