#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? (s + 1) : path;
}

static int make_link(const char *target, const char *linkpath, int sym, int force) {
    if (force) {
        struct stat st;
        if (lstat(linkpath, &st) == 0 && !S_ISDIR(st.st_mode)) {
            unlink(linkpath);
        }
    }
    int rc = sym ? symlink(target, linkpath) : link(target, linkpath);
    if (rc < 0) {
        fprintf(stderr, "ln: failed to create link '%s': %s\n", linkpath, strerror(errno));
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    int sym = 0;
    int force = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 's':
                sym = 1;
                break;
            case 'f':
                force = 1;
                break;
            default:
                fprintf(stderr, "ln: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    if (argc - idx < 2) {
        fprintf(stderr, "Usage: ln [-sf] TARGET... LINK_NAME\n");
        return 1;
    }

    const char *dst = argv[argc - 1];
    struct stat dst_st;
    int dst_is_dir = (stat(dst, &dst_st) == 0 && S_ISDIR(dst_st.st_mode));

    if (argc - idx > 2 && !dst_is_dir) {
        fprintf(stderr, "ln: target '%s' is not a directory\n", dst);
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc - 1; i++) {
        if (dst_is_dir) {
            char full[1024];
            snprintf(full, sizeof(full), "%s/%s", dst, base_name(argv[i]));
            if (make_link(argv[i], full, sym, force) != 0) {
                rc = 1;
            }
        } else {
            if (make_link(argv[i], dst, sym, force) != 0) {
                rc = 1;
            }
        }
    }
    return rc;
}
