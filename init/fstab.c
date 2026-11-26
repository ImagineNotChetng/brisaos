#define _POSIX_C_SOURCE 200809L

#include "fstab.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>

/* Copies one whitespace-delimited token from *cursor into out; returns 0 or -1. */
static int next_token(const char **cursor, char *out, size_t out_sz) {
    const char *p = *cursor;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p == '\0') {
        return -1;
    }
    const char *start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        p++;
    }
    size_t len = (size_t)(p - start);
    if (len >= out_sz) {
        return -1;
    }
    memcpy(out, start, len);
    out[len] = '\0';
    *cursor = p;
    return 0;
}

int fstab_parse_file(const char *path, struct fstab_entry *entries, size_t max_entries,
                     size_t *out_count) {
    if (!path || !entries || !out_count) {
        return -1;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        return -1;
    }

    size_t count = 0;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        const char *p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            p++;
        }
        if (*p == '\0' || *p == '#') {
            continue;
        }
        if (count >= max_entries) {
            fclose(f);
            return -1;
        }

        struct fstab_entry e;
        memset(&e, 0, sizeof(e));
        if (next_token(&p, e.fs_spec, sizeof(e.fs_spec)) < 0 ||
            next_token(&p, e.mountpoint, sizeof(e.mountpoint)) < 0 ||
            next_token(&p, e.fstype, sizeof(e.fstype)) < 0 ||
            next_token(&p, e.options, sizeof(e.options)) < 0) {
            fclose(f);
            return -1;
        }

        char num[16];
        if (next_token(&p, num, sizeof(num)) == 0) {
            e.dump = atoi(num);
        }
        if (next_token(&p, num, sizeof(num)) == 0) {
            e.pass = atoi(num);
        }

        entries[count++] = e;
    }

    fclose(f);
    *out_count = count;
    return 0;
}

void fstab_parse_options(const char *opts, unsigned long *flags_out, char *data_out,
                         size_t data_sz, int *nofail_out) {
    if (flags_out) {
        *flags_out = 0;
    }
    if (data_out && data_sz > 0) {
        data_out[0] = '\0';
    }
    if (nofail_out) {
        *nofail_out = 0;
    }
    if (!opts || opts[0] == '\0') {
        return;
    }

    char copy[256];
    snprintf(copy, sizeof(copy), "%s", opts);

    size_t used = 0;
    char *saveptr = NULL;
    for (char *tok = strtok_r(copy, ",", &saveptr); tok != NULL;
         tok = strtok_r(NULL, ",", &saveptr)) {
        if (strcmp(tok, "defaults") == 0 || strcmp(tok, "rw") == 0) {
            continue;
        } else if (strcmp(tok, "ro") == 0) {
            if (flags_out) {
                *flags_out |= MS_RDONLY;
            }
        } else if (strcmp(tok, "nosuid") == 0) {
            if (flags_out) {
                *flags_out |= MS_NOSUID;
            }
        } else if (strcmp(tok, "nodev") == 0) {
            if (flags_out) {
                *flags_out |= MS_NODEV;
            }
        } else if (strcmp(tok, "noexec") == 0) {
            if (flags_out) {
                *flags_out |= MS_NOEXEC;
            }
        } else if (strcmp(tok, "relatime") == 0) {
            if (flags_out) {
                *flags_out |= MS_RELATIME;
            }
        } else if (strcmp(tok, "sync") == 0) {
            if (flags_out) {
                *flags_out |= MS_SYNCHRONOUS;
            }
        } else if (strcmp(tok, "nofail") == 0) {
            if (nofail_out) {
                *nofail_out = 1;
            }
        } else if (data_out && data_sz > 0) {
            int n = snprintf(data_out + used, data_sz - used, "%s%s",
                             used > 0 ? "," : "", tok);
            if (n > 0 && used + (size_t)n < data_sz) {
                used += (size_t)n;
            }
        }
    }
}
