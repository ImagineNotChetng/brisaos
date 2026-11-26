#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/klog.h>

static void print_dmesg(const char *buf, int len) {
    int line_start = 1;
    for (int i = 0; i < len; i++) {
        if (line_start && buf[i] == '<') {
            int j = i + 1;
            while (j < len && buf[j] >= '0' && buf[j] <= '9') {
                j++;
            }
            if (j < len && buf[j] == '>') {
                i = j;
                line_start = 0;
                continue;
            }
        }
        putchar(buf[i]);
        line_start = (buf[i] == '\n');
    }
    if (len > 0 && buf[len - 1] != '\n') {
        putchar('\n');
    }
}

int main(int argc, char **argv) {
    int clear_after = 0;
    int set_level = -1;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0) {
            clear_after = 1;
        } else if (strcmp(argv[i], "-n") == 0) {
            if (++i >= argc) {
                fprintf(stderr, "dmesg: -n requires a level (1-8)\n");
                return 1;
            }
            set_level = atoi(argv[i]);
        } else {
            fprintf(stderr, "Usage: dmesg [-c] [-n LEVEL]\n");
            return 1;
        }
    }

    if (set_level >= 0) {
        if (klogctl(8, NULL, set_level) < 0) {
            perror("dmesg: klogctl");
            return 1;
        }
        return 0;
    }

    int sz = klogctl(10, NULL, 0);
    if (sz <= 0) {
        sz = 16384;
    }

    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        return 1;
    }

    int n = klogctl(clear_after ? 4 : 3, buf, sz);
    if (n < 0) {
        fprintf(stderr, "dmesg: klogctl failed: %s\n", strerror(errno));
        free(buf);
        return 1;
    }
    buf[n] = '\0';

    print_dmesg(buf, n);
    free(buf);
    return 0;
}
