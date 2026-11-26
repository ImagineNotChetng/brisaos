#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: sleep SECONDS\n");
        return 1;
    }

    double total = 0.0;
    for (int i = 1; i < argc; i++) {
        char *end = NULL;
        errno = 0;
        double val = strtod(argv[i], &end);
        if (errno != 0 || end == argv[i] || *end != '\0' || val < 0.0 || !isfinite(val)) {
            fprintf(stderr, "sleep: invalid time interval '%s'\n", argv[i]);
            return 1;
        }
        total += val;
    }

    struct timespec req;
    req.tv_sec = (time_t)total;
    req.tv_nsec = (long)((total - (double)req.tv_sec) * 1000000000.0);
    if (req.tv_nsec >= 1000000000L) {
        req.tv_sec++;
        req.tv_nsec -= 1000000000L;
    }

    while (nanosleep(&req, &req) < 0) {
        if (errno != EINTR) {
            return 1;
        }
    }
    return 0;
}
