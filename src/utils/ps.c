#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int is_numeric_name(const char *s) {
    if (!s || *s == '\0') {
        return 0;
    }
    for (const char *p = s; *p != '\0'; p++) {
        if (!isdigit((unsigned char)*p)) {
            return 0;
        }
    }
    return 1;
}

static void read_cmdline(const char *pid_str, const char *fallback, char *out, size_t out_sz) {
    char path[300];
    snprintf(path, sizeof(path), "/proc/%s/cmdline", pid_str);
    FILE *f = fopen(path, "rb");
    if (f) {
        size_t n = fread(out, 1, out_sz - 1, f);
        fclose(f);
        if (n > 0) {
            for (size_t i = 0; i + 1 < n; i++) {
                if (out[i] == '\0') {
                    out[i] = ' ';
                }
            }
            out[n] = '\0';
            while (n > 0 && out[n - 1] == ' ') {
                out[--n] = '\0';
            }
            if (out[0] != '\0') {
                return;
            }
        }
    }
    snprintf(out, out_sz, "[%s]", fallback);
}

int main(void) {
    DIR *proc = opendir("/proc");
    if (!proc) {
        perror("ps: opendir /proc");
        return 1;
    }

    printf("%6s %6s %4s %s\n", "PID", "PPID", "STAT", "CMD");

    struct dirent *ent;
    while ((ent = readdir(proc)) != NULL) {
        if (!is_numeric_name(ent->d_name)) {
            continue;
        }
        char stat_path[300];
        snprintf(stat_path, sizeof(stat_path), "/proc/%s/stat", ent->d_name);
        FILE *f = fopen(stat_path, "r");
        if (!f) {
            continue;
        }
        char buf[512];
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        if (n == 0) {
            continue;
        }
        buf[n] = '\0';

        char *lparen = strchr(buf, '(');
        char *rparen = strrchr(buf, ')');
        if (!lparen || !rparen || rparen <= lparen) {
            continue;
        }
        *rparen = '\0';
        const char *comm = lparen + 1;

        char state = '?';
        int ppid = 0;
        if (sscanf(rparen + 2, "%c %d", &state, &ppid) != 2) {
            continue;
        }

        char cmd[256];
        read_cmdline(ent->d_name, comm, cmd, sizeof(cmd));
        printf("%6d %6d   %c  %s\n", atoi(ent->d_name), ppid, state, cmd);
    }

    closedir(proc);
    return 0;
}
