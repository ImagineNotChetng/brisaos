#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(int argc, char **argv) {
    int no_create = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-c") == 0) {
            no_create = 1;
            idx++;
        } else {
            fprintf(stderr, "touch: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    if (idx >= argc) {
        fprintf(stderr, "Usage: touch [-c] FILE...\n");
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc; i++) {
        if (utimensat(AT_FDCWD, argv[i], NULL, 0) == 0) {
            continue;
        }
        if (errno != ENOENT) {
            fprintf(stderr, "touch: '%s': %s\n", argv[i], strerror(errno));
            rc = 1;
            continue;
        }
        if (no_create) {
            continue;
        }
        int fd = open(argv[i], O_WRONLY | O_CREAT, 0644);
        if (fd < 0) {
            fprintf(stderr, "touch: cannot create '%s': %s\n", argv[i], strerror(errno));
            rc = 1;
        } else {
            close(fd);
        }
    }
    return rc;
}
