#define _GNU_SOURCE

#include "uevent.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Copies src into a fixed-size field, truncating safely. */
static void set_field(char *dst, size_t dst_sz, const char *src) {
    snprintf(dst, dst_sz, "%s", src);
}

int uevent_parse(const char *buf, size_t len, struct uevent *ev) {
    if (!buf || !ev || len == 0) {
        return -1;
    }

    memset(ev, 0, sizeof(*ev));
    ev->major = -1;
    ev->minor = -1;

    /* Kernel messages start with "action@devpath"; libudev messages start with "libudev". */
    size_t head_len = strnlen(buf, len);
    if (head_len == len || memchr(buf, '@', head_len) == NULL) {
        return -1;
    }

    size_t pos = head_len + 1;
    while (pos < len) {
        const char *kv = buf + pos;
        size_t kv_len = strnlen(kv, len - pos);
        if (kv_len == len - pos) {
            break; /* unterminated trailing field */
        }
        pos += kv_len + 1;

        const char *eq = memchr(kv, '=', kv_len);
        if (!eq) {
            continue;
        }
        size_t key_len = (size_t)(eq - kv);
        const char *val = eq + 1;

        if (key_len == 6 && strncmp(kv, "ACTION", 6) == 0) {
            set_field(ev->action, sizeof(ev->action), val);
        } else if (key_len == 7 && strncmp(kv, "DEVPATH", 7) == 0) {
            set_field(ev->devpath, sizeof(ev->devpath), val);
        } else if (key_len == 9 && strncmp(kv, "SUBSYSTEM", 9) == 0) {
            set_field(ev->subsystem, sizeof(ev->subsystem), val);
        } else if (key_len == 7 && strncmp(kv, "DEVNAME", 7) == 0) {
            set_field(ev->devname, sizeof(ev->devname), val);
        } else if (key_len == 7 && strncmp(kv, "DEVTYPE", 7) == 0) {
            set_field(ev->devtype, sizeof(ev->devtype), val);
        } else if (key_len == 8 && strncmp(kv, "MODALIAS", 8) == 0) {
            set_field(ev->modalias, sizeof(ev->modalias), val);
        } else if (key_len == 5 && strncmp(kv, "MAJOR", 5) == 0) {
            ev->major = atoi(val);
        } else if (key_len == 5 && strncmp(kv, "MINOR", 5) == 0) {
            ev->minor = atoi(val);
        } else if (key_len == 10 && strncmp(kv, "SYNTH_UUID", 10) == 0) {
            ev->synthetic = 1;
        }
    }

    if (ev->action[0] == '\0' || ev->devpath[0] == '\0') {
        return -1;
    }
    return 0;
}
