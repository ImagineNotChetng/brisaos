#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>
#include <time.h>

int main(int argc, char **argv) {
    int utc = 0;
    const char *fmt = "%a %b %e %H:%M:%S %Z %Y";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-u") == 0) {
            utc = 1;
        } else if (argv[i][0] == '+') {
            fmt = argv[i] + 1;
        } else {
            fprintf(stderr, "Usage: date [-u] [+FORMAT]\n");
            return 1;
        }
    }

    time_t now = time(NULL);
    struct tm tm_buf;
    struct tm *tm_ptr = utc ? gmtime_r(&now, &tm_buf) : localtime_r(&now, &tm_buf);
    if (!tm_ptr) {
        perror("date");
        return 1;
    }

    char out[256];
    if (strftime(out, sizeof(out), fmt, tm_ptr) == 0 && fmt[0] != '\0') {
        fprintf(stderr, "date: format output too long\n");
        return 1;
    }
    printf("%s\n", out);
    return 0;
}
