#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

struct wc_opts {
    int lines;
    int words;
    int bytes;
};

static void print_counts(unsigned long long l, unsigned long long w, unsigned long long c,
                         const struct wc_opts *opts, const char *label) {
    if (opts->lines) {
        printf("%7llu ", l);
    }
    if (opts->words) {
        printf("%7llu ", w);
    }
    if (opts->bytes) {
        printf("%7llu ", c);
    }
    if (label) {
        printf("%s", label);
    }
    putchar('\n');
}

static int wc_stream(FILE *in, unsigned long long *l_out, unsigned long long *w_out,
                     unsigned long long *c_out) {
    unsigned long long l = 0, w = 0, c = 0;
    int in_word = 0;
    int ch;

    while ((ch = fgetc(in)) != EOF) {
        c++;
        if (ch == '\n') {
            l++;
        }
        if (isspace((unsigned char)ch)) {
            in_word = 0;
        } else if (!in_word) {
            in_word = 1;
            w++;
        }
    }

    *l_out = l;
    *w_out = w;
    *c_out = c;
    return ferror(in) ? 1 : 0;
}

int main(int argc, char **argv) {
    struct wc_opts opts = {0};
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 'l':
                opts.lines = 1;
                break;
            case 'w':
                opts.words = 1;
                break;
            case 'c':
                opts.bytes = 1;
                break;
            default:
                fprintf(stderr, "wc: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    if (!opts.lines && !opts.words && !opts.bytes) {
        opts.lines = 1;
        opts.words = 1;
        opts.bytes = 1;
    }

    if (idx >= argc) {
        unsigned long long l = 0, w = 0, c = 0;
        if (wc_stream(stdin, &l, &w, &c) != 0) {
            return 1;
        }
        print_counts(l, w, c, &opts, NULL);
        return 0;
    }

    int multi = (argc - idx) > 1;
    unsigned long long tot_l = 0, tot_w = 0, tot_c = 0;
    int rc = 0;

    for (int i = idx; i < argc; i++) {
        unsigned long long l = 0, w = 0, c = 0;
        if (strcmp(argv[i], "-") == 0) {
            if (wc_stream(stdin, &l, &w, &c) != 0) {
                rc = 1;
            }
        } else {
            FILE *f = fopen(argv[i], "rb");
            if (!f) {
                fprintf(stderr, "wc: %s: %s\n", argv[i], strerror(errno));
                rc = 1;
                continue;
            }
            if (wc_stream(f, &l, &w, &c) != 0) {
                rc = 1;
            }
            fclose(f);
        }
        tot_l += l;
        tot_w += w;
        tot_c += c;
        print_counts(l, w, c, &opts, argv[i]);
    }

    if (multi) {
        print_counts(tot_l, tot_w, tot_c, &opts, "total");
    }
    return rc;
}
