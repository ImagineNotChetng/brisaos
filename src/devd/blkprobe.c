#define _GNU_SOURCE

#include "blkprobe.h"
#include "rootdev.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Reads exactly len bytes at offset; returns 0 on success, -1 otherwise. */
static int read_at(int fd, unsigned char *buf, size_t len, off_t off) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = pread(fd, buf + got, len - got, off + (off_t)got);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return -1;
        }
        got += (size_t)n;
    }
    return 0;
}

/* Copies a space-padded FAT label, trimming trailing spaces; "NO NAME" becomes empty. */
static void copy_fat_label(char out[17], const unsigned char *src) {
    memcpy(out, src, 11);
    out[11] = '\0';
    for (int i = 10; i >= 0 && (out[i] == ' ' || out[i] == '\0'); i--) {
        out[i] = '\0';
    }
    if (strcmp(out, "NO NAME") == 0) {
        out[0] = '\0';
    }
}

/* Detects a FAT boot sector; returns 0 and fills out on success. */
static int probe_vfat(int fd, struct blk_info *out) {
    unsigned char bs[512];
    if (read_at(fd, bs, sizeof(bs), 0) < 0 || bs[510] != 0x55 || bs[511] != 0xAA) {
        return -1;
    }

    const unsigned char *serial;
    const unsigned char *label;
    if (memcmp(bs + 82, "FAT32", 5) == 0) {
        serial = bs + 67;
        label = bs + 71;
    } else if (memcmp(bs + 54, "FAT1", 4) == 0) {
        serial = bs + 39;
        label = bs + 43;
    } else {
        return -1;
    }

    snprintf(out->fstype, sizeof(out->fstype), "vfat");
    snprintf(out->uuid, sizeof(out->uuid), "%02X%02X-%02X%02X",
             serial[3], serial[2], serial[1], serial[0]);
    copy_fat_label(out->label, label);
    return 0;
}

int blkprobe_fd(int fd, struct blk_info *out) {
    memset(out, 0, sizeof(*out));
    if (ext4_read_super_ids(fd, out->uuid, out->label) == 0) {
        snprintf(out->fstype, sizeof(out->fstype), "ext4");
        return 0;
    }
    memset(out, 0, sizeof(*out));
    return probe_vfat(fd, out);
}

int blkprobe_safe_name(const char *label, char *out, int out_sz) {
    int n = 0;
    for (; label[n] != '\0' && n < out_sz - 1; n++) {
        unsigned char c = (unsigned char)label[n];
        out[n] = (c == '/' || c <= ' ' || c == 0x7f) ? '_' : (char)c;
    }
    out[n] = '\0';
    if (strcmp(out, ".") == 0 || strcmp(out, "..") == 0) {
        out[0] = '\0';
        n = 0;
    }
    return n;
}
