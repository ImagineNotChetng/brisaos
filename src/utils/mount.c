#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>

static int list_mounts(void) {
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) {
        perror("mount: /proc/mounts");
        return 1;
    }
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        fputs(line, stdout);
    }
    fclose(f);
    return 0;
}

static void parse_mount_opts(const char *opts, unsigned long *flags, char *data, size_t data_sz) {
    data[0] = '\0';
    if (!opts || opts[0] == '\0') {
        return;
    }

    char *copy = strdup(opts);
    if (!copy) {
        return;
    }

    size_t used = 0;
    char *saveptr = NULL;
    for (char *tok = strtok_r(copy, ",", &saveptr); tok != NULL;
         tok = strtok_r(NULL, ",", &saveptr)) {
        if (strcmp(tok, "ro") == 0) {
            *flags |= MS_RDONLY;
        } else if (strcmp(tok, "rw") == 0) {
            *flags &= ~MS_RDONLY;
        } else if (strcmp(tok, "nosuid") == 0) {
            *flags |= MS_NOSUID;
        } else if (strcmp(tok, "nodev") == 0) {
            *flags |= MS_NODEV;
        } else if (strcmp(tok, "noexec") == 0) {
            *flags |= MS_NOEXEC;
        } else if (strcmp(tok, "remount") == 0) {
            *flags |= MS_REMOUNT;
        } else if (strcmp(tok, "bind") == 0) {
            *flags |= MS_BIND;
        } else if (strcmp(tok, "defaults") == 0) {
            /* defaults = 0 */
        } else {
            int n = snprintf(data + used, data_sz - used, "%s%s", used > 0 ? "," : "", tok);
            if (n > 0 && used + (size_t)n < data_sz) {
                used += (size_t)n;
            }
        }
    }
    free(copy);
}

int main(int argc, char **argv) {
    const char *fstype = NULL;
    const char *opts = NULL;
    unsigned long flags = 0;
    int idx = 1;

    if (argc == 1) {
        return list_mounts();
    }

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-t") == 0) {
            idx++;
            if (idx >= argc) {
                fprintf(stderr, "mount: -t requires a filesystem type\n");
                return 1;
            }
            fstype = argv[idx++];
        } else if (strcmp(argv[idx], "-o") == 0) {
            idx++;
            if (idx >= argc) {
                fprintf(stderr, "mount: -o requires options\n");
                return 1;
            }
            opts = argv[idx++];
        } else if (strcmp(argv[idx], "-r") == 0) {
            flags |= MS_RDONLY;
            idx++;
        } else if (strcmp(argv[idx], "-w") == 0) {
            flags &= ~MS_RDONLY;
            idx++;
        } else {
            fprintf(stderr, "mount: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    if (argc - idx < 2) {
        fprintf(stderr, "Usage: mount [-t TYPE] [-o OPTS] [-rw] SOURCE TARGET\n");
        return 1;
    }

    const char *source = argv[idx];
    const char *target = argv[idx + 1];
    char data[256];
    parse_mount_opts(opts, &flags, data, sizeof(data));

    if (mount(source, target, fstype, flags, data[0] ? data : NULL) < 0) {
        fprintf(stderr, "mount: mounting %s on %s failed: %s\n", source, target, strerror(errno));
        return 1;
    }
    return 0;
}
