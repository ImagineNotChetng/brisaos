#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int cat_stream(FILE *in, int numbered, long *lineno) {
    if (!numbered) {
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
            if (fwrite(buf, 1, n, stdout) != n) {
                return 1;
            }
        }
        return ferror(in) ? 1 : 0;
    }

    char *line = NULL;
    size_t cap = 0;
    ssize_t nread;
    while ((nread = getline(&line, &cap, in)) >= 0) {
        printf("%6ld\t", ++(*lineno));
        fwrite(line, 1, (size_t)nread, stdout);
    }
    free(line);
    return ferror(in) ? 1 : 0;
}

int main(int argc, char **argv) {
    int numbered = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-n") == 0) {
            numbered = 1;
            idx++;
        } else {
            fprintf(stderr, "cat: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    long lineno = 0;
    if (idx >= argc) {
        return cat_stream(stdin, numbered, &lineno);
    }

    int rc = 0;
    for (int i = idx; i < argc; i++) {
        if (strcmp(argv[i], "-") == 0) {
            if (cat_stream(stdin, numbered, &lineno) != 0) {
                rc = 1;
            }
            continue;
        }
        FILE *f = fopen(argv[i], "rb");
        if (!f) {
            fprintf(stderr, "cat: %s: %s\n", argv[i], strerror(errno));
            rc = 1;
            continue;
        }
        if (cat_stream(f, numbered, &lineno) != 0) {
            rc = 1;
        }
        fclose(f);
    }
    return rc;
}
