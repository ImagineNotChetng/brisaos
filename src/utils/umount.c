#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>

int main(int argc, char **argv) {
    int flags = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            if (*p == 'f') {
                flags |= MNT_FORCE;
            } else if (*p == 'l') {
                flags |= MNT_DETACH;
            } else {
                fprintf(stderr, "umount: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    if (idx >= argc) {
        fprintf(stderr, "Usage: umount [-fl] TARGET...\n");
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc; i++) {
        if (umount2(argv[i], flags) < 0) {
            fprintf(stderr, "umount: %s: %s\n", argv[i], strerror(errno));
            rc = 1;
        }
    }
    return rc;
}
