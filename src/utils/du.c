#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

static void print_du_line(unsigned long long bytes, const char *path, int human) {
    if (!human) {
        printf("%llu\t%s\n", (bytes + 1023ULL) / 1024ULL, path);
        return;
    }
    double v = (double)bytes;
    const char *u = "B";
    if (v >= 1024.0 * 1024.0 * 1024.0) {
        v /= (1024.0 * 1024.0 * 1024.0);
        u = "G";
    } else if (v >= 1024.0 * 1024.0) {
        v /= (1024.0 * 1024.0);
        u = "M";
    } else if (v >= 1024.0) {
        v /= 1024.0;
        u = "K";
    }
    printf("%.1f%s\t%s\n", v, u, path);
}

static unsigned long long walk_du(const char *path, int summary, int all_files, int human,
                                  int is_top, int *err) {
    struct stat st;
    if (lstat(path, &st) < 0) {
        fprintf(stderr, "du: cannot access '%s': %s\n", path, strerror(errno));
        *err = 1;
        return 0;
    }

    unsigned long long bytes = (unsigned long long)st.st_blocks * 512ULL;

    if (!S_ISDIR(st.st_mode)) {
        if (is_top || (all_files && !summary)) {
            print_du_line(bytes, path, human);
        }
        return bytes;
    }

    DIR *d = opendir(path);
    if (!d) {
        fprintf(stderr, "du: cannot read directory '%s': %s\n", path, strerror(errno));
        *err = 1;
        return bytes;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char sub[1024];
        if (strcmp(path, "/") == 0) {
            snprintf(sub, sizeof(sub), "/%s", ent->d_name);
        } else {
            snprintf(sub, sizeof(sub), "%s/%s", path, ent->d_name);
        }
        bytes += walk_du(sub, summary, all_files, human, 0, err);
    }
    closedir(d);

    if (is_top || !summary) {
        print_du_line(bytes, path, human);
    }
    return bytes;
}

int main(int argc, char **argv) {
    int summary = 0;
    int all_files = 0;
    int human = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 's':
                summary = 1;
                break;
            case 'a':
                all_files = 1;
                break;
            case 'h':
                human = 1;
                break;
            default:
                fprintf(stderr, "du: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    int err = 0;
    if (idx >= argc) {
        walk_du(".", summary, all_files, human, 1, &err);
        return err;
    }

    for (int i = idx; i < argc; i++) {
        walk_du(argv[i], summary, all_files, human, 1, &err);
    }
    return err;
}
