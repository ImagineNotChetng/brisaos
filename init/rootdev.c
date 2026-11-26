#define _GNU_SOURCE

#include "rootdev.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define EXT4_SUPER_OFFSET 1024
#define EXT4_SUPER_SIZE   256
#define EXT4_MAGIC_OFF    0x38
#define EXT4_UUID_OFF     0x68
#define EXT4_LABEL_OFF    0x78
#define EXT4_MAGIC        0xEF53U

int cmdline_get_root(const char *cmdline, char *out, size_t out_sz) {
    if (!cmdline || !out || out_sz == 0) {
        return -1;
    }

    const char *p = cmdline;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
            p++;
        }
        size_t tok_len = (size_t)(p - start);
        if (tok_len > 5 && strncmp(start, "root=", 5) == 0) {
            size_t val_len = tok_len - 5;
            if (val_len >= out_sz) {
                return -1;
            }
            memcpy(out, start + 5, val_len);
            out[val_len] = '\0';
            return 1;
        }
    }

    out[0] = '\0';
    return 0;
}

int cmdline_has_flag(const char *cmdline, const char *flag) {
    if (!cmdline || !flag || flag[0] == '\0') {
        return 0;
    }

    size_t flag_len = strlen(flag);
    const char *p = cmdline;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
            p++;
        }
        if (*p == '\0') {
            break;
        }
        const char *start = p;
        while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') {
            p++;
        }
        size_t tok_len = (size_t)(p - start);
        if (tok_len == flag_len && strncmp(start, flag, flag_len) == 0) {
            return 1;
        }
    }
    return 0;
}

enum fsck_result fsck_interpret_status(int wait_status) {
    if (!WIFEXITED(wait_status)) {
        return FSCK_FAILED;
    }
    int code = WEXITSTATUS(wait_status);
    if (code == 0) {
        return FSCK_OK;
    }
    if (code == 1 || code == 2) {
        return FSCK_REPAIRED;
    }
    return FSCK_FAILED;
}

int ext4_read_super_ids(int fd, char uuid_out[37], char label_out[17]) {
    unsigned char sb[EXT4_SUPER_SIZE];
    size_t got = 0;

    if (fd < 0 || !uuid_out || !label_out) {
        return -1;
    }

    while (got < sizeof(sb)) {
        ssize_t n = pread(fd, sb + got, sizeof(sb) - got,
                          (off_t)(EXT4_SUPER_OFFSET + got));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (n == 0) {
            return -1;
        }
        got += (size_t)n;
    }

    unsigned int magic = (unsigned int)sb[EXT4_MAGIC_OFF] |
                         ((unsigned int)sb[EXT4_MAGIC_OFF + 1] << 8);
    if (magic != EXT4_MAGIC) {
        return -1;
    }

    const unsigned char *u = sb + EXT4_UUID_OFF;
    snprintf(uuid_out, 37,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7],
             u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);

    memcpy(label_out, sb + EXT4_LABEL_OFF, 16);
    label_out[16] = '\0';
    return 0;
}

/* Case-insensitive ASCII comparison for UUID matching. */
static int eq_nocase(const char *a, const char *b) {
    while (*a != '\0' && *b != '\0') {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/* Skips virtual block devices that cannot back the persistent rootfs. */
static int is_skip_block(const char *name) {
    return strncmp(name, "loop", 4) == 0 ||
           strncmp(name, "ram", 3) == 0 ||
           strncmp(name, "zram", 4) == 0;
}

static int scan_block_devices(const char *want_label, const char *want_uuid,
                              char *dev_path_out, size_t out_sz) {
    DIR *d = opendir("/sys/class/block");
    if (!d) {
        return -1;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.' || is_skip_block(ent->d_name)) {
            continue;
        }
        char dev_path[256];
        int n = snprintf(dev_path, sizeof(dev_path), "/dev/%s", ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(dev_path) || (size_t)n >= out_sz) {
            continue;
        }

        int fd = open(dev_path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        char uuid[37];
        char label[17];
        int ok = (ext4_read_super_ids(fd, uuid, label) == 0);
        close(fd);

        if (!ok) {
            continue;
        }
        if ((want_label && strcmp(label, want_label) == 0) ||
            (want_uuid && eq_nocase(uuid, want_uuid))) {
            snprintf(dev_path_out, out_sz, "%s", dev_path);
            closedir(d);
            return 0;
        }
    }

    closedir(d);
    return -1;
}

int resolve_root_device(const char *root_spec, char *dev_path_out, size_t out_sz,
                        int timeout_ms) {
    if (!root_spec || !dev_path_out || out_sz == 0) {
        return -1;
    }

    const char *want_label = NULL;
    const char *want_uuid = NULL;
    int direct_dev = 0;

    if (strncmp(root_spec, "/dev/", 5) == 0) {
        direct_dev = 1;
    } else if (strncmp(root_spec, "LABEL=", 6) == 0) {
        want_label = root_spec + 6;
    } else if (strncmp(root_spec, "UUID=", 5) == 0) {
        want_uuid = root_spec + 5;
    } else {
        return -1;
    }

    int elapsed = 0;
    while (1) {
        if (direct_dev) {
            if (access(root_spec, F_OK) == 0) {
                if (strlen(root_spec) >= out_sz) {
                    return -1;
                }
                snprintf(dev_path_out, out_sz, "%s", root_spec);
                return 0;
            }
        } else {
            if (scan_block_devices(want_label, want_uuid, dev_path_out, out_sz) == 0) {
                return 0;
            }
        }

        if (elapsed >= timeout_ms) {
            break;
        }
        usleep(50000);
        elapsed += 50;
    }

    return -1;
}
