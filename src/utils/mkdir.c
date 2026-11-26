#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int mkdir_parents(const char *path, mode_t mode) {
    char *copy = strdup(path);
    if (!copy) {
        return 1;
    }

    size_t len = strlen(copy);
    while (len > 1 && copy[len - 1] == '/') {
        copy[--len] = '\0';
    }

    for (char *p = copy + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(copy, 0755) < 0 && errno != EEXIST) {
                fprintf(stderr, "mkdir: cannot create '%s': %s\n", copy, strerror(errno));
                free(copy);
                return 1;
            }
            *p = '/';
        }
    }

    if (mkdir(copy, mode) < 0 && errno != EEXIST) {
        fprintf(stderr, "mkdir: cannot create '%s': %s\n", copy, strerror(errno));
        free(copy);
        return 1;
    }

    struct stat st;
    if (stat(copy, &st) == 0 && !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "mkdir: '%s' exists and is not a directory\n", copy);
        free(copy);
        return 1;
    }

    free(copy);
    return 0;
}

int main(int argc, char **argv) {
    int parents = 0;
    mode_t mode = 0755;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-p") == 0) {
            parents = 1;
            idx++;
        } else if (strcmp(argv[idx], "-m") == 0) {
            idx++;
            if (idx >= argc) {
                fprintf(stderr, "mkdir: -m requires a mode\n");
                return 1;
            }
            char *end = NULL;
            unsigned long m = strtoul(argv[idx++], &end, 8);
            if (*end != '\0' || m > 07777UL) {
                fprintf(stderr, "mkdir: invalid mode '%s'\n", argv[idx - 1]);
                return 1;
            }
            mode = (mode_t)m;
        } else {
            fprintf(stderr, "mkdir: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    if (idx >= argc) {
        fprintf(stderr, "Usage: mkdir [-p] [-m MODE] DIR...\n");
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc; i++) {
        if (parents) {
            if (mkdir_parents(argv[i], mode) != 0) {
                rc = 1;
            }
        } else {
            if (mkdir(argv[i], mode) < 0) {
                fprintf(stderr, "mkdir: cannot create '%s': %s\n", argv[i], strerror(errno));
                rc = 1;
            }
        }
    }
    return rc;
}
