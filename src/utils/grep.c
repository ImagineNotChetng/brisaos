#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct grep_opts {
    int ignore_case;
    int invert;
    int line_numbers;
    int count_only;
    int quiet;
    int extended;
    int fixed;
};

static int grep_stream(FILE *f, const char *label, int show_label,
                       const struct grep_opts *opts, const regex_t *re,
                       const char *pattern, int *any_match) {
    char *line = NULL;
    size_t cap = 0;
    ssize_t nread;
    long lineno = 0;
    long matches = 0;

    while ((nread = getline(&line, &cap, f)) >= 0) {
        lineno++;
        if (nread > 0 && line[nread - 1] == '\n') {
            line[nread - 1] = '\0';
        }

        int matched = 0;
        if (opts->fixed) {
            matched = (strstr(line, pattern) != NULL);
        } else {
            matched = (regexec(re, line, 0, NULL, 0) == 0);
        }
        if (opts->invert) {
            matched = !matched;
        }

        if (matched) {
            matches++;
            *any_match = 1;
            if (opts->quiet) {
                free(line);
                return 0;
            }
            if (!opts->count_only) {
                if (show_label) {
                    printf("%s:", label);
                }
                if (opts->line_numbers) {
                    printf("%ld:", lineno);
                }
                printf("%s\n", line);
            }
        }
    }

    free(line);

    if (opts->count_only && !opts->quiet) {
        if (show_label) {
            printf("%s:", label);
        }
        printf("%ld\n", matches);
    }

    return 0;
}

int main(int argc, char **argv) {
    struct grep_opts opts = {0};
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 'i':
                opts.ignore_case = 1;
                break;
            case 'v':
                opts.invert = 1;
                break;
            case 'n':
                opts.line_numbers = 1;
                break;
            case 'c':
                opts.count_only = 1;
                break;
            case 'q':
                opts.quiet = 1;
                break;
            case 'E':
                opts.extended = 1;
                break;
            case 'F':
                opts.fixed = 1;
                break;
            default:
                fprintf(stderr, "grep: unknown option -%c\n", *p);
                return 2;
            }
        }
        idx++;
    }

    if (idx >= argc) {
        fprintf(stderr, "Usage: grep [-ivncqEF] PATTERN [FILE...]\n");
        return 2;
    }

    const char *pattern = argv[idx++];
    regex_t re;
    if (!opts.fixed) {
        int cflags = REG_NOSUB;
        if (opts.extended) {
            cflags |= REG_EXTENDED;
        }
        if (opts.ignore_case) {
            cflags |= REG_ICASE;
        }
        int rc = regcomp(&re, pattern, cflags);
        if (rc != 0) {
            char errbuf[128];
            regerror(rc, &re, errbuf, sizeof(errbuf));
            fprintf(stderr, "grep: invalid regex: %s\n", errbuf);
            return 2;
        }
    }

    int any_match = 0;
    int had_err = 0;

    if (idx >= argc) {
        grep_stream(stdin, "(standard input)", 0, &opts, &re, pattern, &any_match);
    } else {
        int show_label = (argc - idx) > 1;
        for (; idx < argc; idx++) {
            if (strcmp(argv[idx], "-") == 0) {
                grep_stream(stdin, "(standard input)", show_label, &opts, &re, pattern, &any_match);
            } else {
                FILE *f = fopen(argv[idx], "r");
                if (!f) {
                    fprintf(stderr, "grep: %s: %s\n", argv[idx], strerror(errno));
                    had_err = 1;
                    continue;
                }
                grep_stream(f, argv[idx], show_label, &opts, &re, pattern, &any_match);
                fclose(f);
            }
            if (opts.quiet && any_match) {
                break;
            }
        }
    }

    if (!opts.fixed) {
        regfree(&re);
    }

    if (opts.quiet && any_match) {
        return 0;
    }
    if (had_err) {
        return 2;
    }
    return any_match ? 0 : 1;
}
