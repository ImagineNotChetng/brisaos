#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int remove_path(const char *path, int recursive, int force) {
    struct stat st;
    if (lstat(path, &st) < 0) {
        if (force && errno == ENOENT) {
            return 0;
        }
        fprintf(stderr, "rm: cannot remove '%s': %s\n", path, strerror(errno));
        return 1;
    }

    if (!S_ISDIR(st.st_mode)) {
        if (unlink(path) < 0) {
            if (force && errno == ENOENT) {
                return 0;
            }
            fprintf(stderr, "rm: cannot remove '%s': %s\n", path, strerror(errno));
            return 1;
        }
        return 0;
    }

    if (!recursive) {
        fprintf(stderr, "rm: cannot remove '%s': Is a directory\n", path);
        return 1;
    }

    DIR *d = opendir(path);
    if (!d) {
        fprintf(stderr, "rm: cannot open directory '%s': %s\n", path, strerror(errno));
        return 1;
    }

    int rc = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char sub[1024];
        snprintf(sub, sizeof(sub), "%s/%s", path, ent->d_name);
        if (remove_path(sub, recursive, force) != 0) {
            rc = 1;
        }
    }
    closedir(d);

    if (rmdir(path) < 0) {
        fprintf(stderr, "rm: cannot remove directory '%s': %s\n", path, strerror(errno));
        rc = 1;
    }
    return rc;
}

int main(int argc, char **argv) {
    int recursive = 0;
    int force = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 'r':
            case 'R':
                recursive = 1;
                break;
            case 'f':
                force = 1;
                break;
            default:
                fprintf(stderr, "rm: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    if (idx >= argc) {
        if (force) {
            return 0;
        }
        fprintf(stderr, "Usage: rm [-rf] FILE...\n");
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc; i++) {
        if (remove_path(argv[i], recursive, force) != 0) {
            rc = 1;
        }
    }
    return rc;
}
