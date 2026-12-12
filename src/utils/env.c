#define _XOPEN_SOURCE 700

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern char **environ;

/* env [NAME=VALUE]... [COMMAND [ARG]...]: sets variables, then runs COMMAND or prints the environment. */
int main(int argc, char **argv) {
    int i = 1;
    for (; i < argc && strchr(argv[i], '=') && argv[i][0] != '='; i++) {
        if (putenv(argv[i]) != 0) {
            perror("env");
            return 125;
        }
    }
    if (i < argc) {
        execvp(argv[i], &argv[i]);
        fprintf(stderr, "env: '%s': %s\n", argv[i], strerror(errno));
        return errno == ENOENT ? 127 : 126;
    }
    for (char **e = environ; *e; e++) {
        printf("%s\n", *e);
    }
    return 0;
}
