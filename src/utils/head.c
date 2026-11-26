#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int head_stream(FILE *in, long count) {
    char *line = NULL;
    size_t cap = 0;
    ssize_t nread;
    long shown = 0;

    while (shown < count && (nread = getline(&line, &cap, in)) >= 0) {
        fwrite(line, 1, (size_t)nread, stdout);
        shown++;
    }
    free(line);
    return ferror(in) ? 1 : 0;
}

int main(int argc, char **argv) {
    long count = 10;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-n") == 0) {
            idx++;
            if (idx >= argc) {
                fprintf(stderr, "head: -n requires a count\n");
                return 1;
            }
            char *end = NULL;
            long v = strtol(argv[idx++], &end, 10);
            if (*end != '\0' || v < 0) {
                fprintf(stderr, "head: invalid count '%s'\n", argv[idx - 1]);
                return 1;
            }
            count = v;
        } else {
            fprintf(stderr, "head: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    if (idx >= argc) {
        return head_stream(stdin, count);
    }

    int multi = (argc - idx) > 1;
    int rc = 0;
    for (int i = idx; i < argc; i++) {
        int is_stdin = (strcmp(argv[i], "-") == 0);
        if (multi) {
            printf("==> %s <==\n", is_stdin ? "standard input" : argv[i]);
        }
        if (is_stdin) {
            if (head_stream(stdin, count) != 0) {
                rc = 1;
            }
        } else {
            FILE *f = fopen(argv[i], "r");
            if (!f) {
                fprintf(stderr, "head: %s: %s\n", argv[i], strerror(errno));
                rc = 1;
                continue;
            }
            if (head_stream(f, count) != 0) {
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
