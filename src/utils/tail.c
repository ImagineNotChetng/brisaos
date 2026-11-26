#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct tail_slot {
    char *buf;
    size_t cap;
    ssize_t len;
};

static int tail_stream(FILE *in, size_t count) {
    if (count == 0) {
        return 0;
    }

    struct tail_slot *ring = calloc(count, sizeof(*ring));
    if (!ring) {
        return 1;
    }

    size_t total = 0;
    while (1) {
        size_t slot = total % count;
        ssize_t nread = getline(&ring[slot].buf, &ring[slot].cap, in);
        if (nread < 0) {
            break;
        }
        ring[slot].len = nread;
        total++;
    }

    size_t start = total > count ? (total - count) : 0;
    for (size_t i = start; i < total; i++) {
        size_t slot = i % count;
        fwrite(ring[slot].buf, 1, (size_t)ring[slot].len, stdout);
    }

    for (size_t i = 0; i < count; i++) {
        free(ring[i].buf);
    }
    free(ring);
    return ferror(in) ? 1 : 0;
}

int main(int argc, char **argv) {
    size_t count = 10;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-n") == 0) {
            idx++;
            if (idx >= argc) {
                fprintf(stderr, "tail: -n requires a count\n");
                return 1;
            }
            char *end = NULL;
            long v = strtol(argv[idx++], &end, 10);
            if (*end != '\0' || v < 0) {
                fprintf(stderr, "tail: invalid count '%s'\n", argv[idx - 1]);
                return 1;
            }
            count = (size_t)v;
        } else {
            fprintf(stderr, "tail: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    if (idx >= argc) {
        return tail_stream(stdin, count);
    }

    int multi = (argc - idx) > 1;
    int rc = 0;
    for (int i = idx; i < argc; i++) {
        int is_stdin = (strcmp(argv[i], "-") == 0);
        if (multi) {
            printf("==> %s <==\n", is_stdin ? "standard input" : argv[i]);
        }
        if (is_stdin) {
            if (tail_stream(stdin, count) != 0) {
                rc = 1;
            }
        } else {
            FILE *f = fopen(argv[i], "r");
            if (!f) {
                fprintf(stderr, "tail: %s: %s\n", argv[i], strerror(errno));
                rc = 1;
                continue;
            }
            if (tail_stream(f, count) != 0) {
                rc = 1;
            }
            fclose(f);
        }
        if (multi && i + 1 < argc) {
            putchar('\n');
        }
    }
    return rc;
}
