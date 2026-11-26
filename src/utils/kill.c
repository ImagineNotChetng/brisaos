#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

struct sig_entry {
    const char *name;
    int num;
};

static const struct sig_entry sig_table[] = {
    {"HUP", SIGHUP},   {"INT", SIGINT},   {"QUIT", SIGQUIT}, {"ILL", SIGILL},
    {"ABRT", SIGABRT}, {"KILL", SIGKILL}, {"USR1", SIGUSR1}, {"SEGV", SIGSEGV},
    {"USR2", SIGUSR2}, {"PIPE", SIGPIPE}, {"ALRM", SIGALRM}, {"TERM", SIGTERM},
    {"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"STOP", SIGSTOP}, {"TSTP", SIGTSTP},
};

static int parse_signal(const char *s) {
    if (strncasecmp(s, "SIG", 3) == 0) {
        s += 3;
    }
    if (isdigit((unsigned char)s[0])) {
        char *end = NULL;
        long v = strtol(s, &end, 10);
        if (*end == '\0' && v >= 0 && v < 64) {
            return (int)v;
        }
        return -1;
    }
    for (size_t i = 0; i < sizeof(sig_table) / sizeof(sig_table[0]); i++) {
        if (strcasecmp(s, sig_table[i].name) == 0) {
            return sig_table[i].num;
        }
    }
    return -1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: kill [-s SIG | -SIG] PID...\n");
        return 1;
    }

    int sig = SIGTERM;
    int idx = 1;

    if (strcmp(argv[idx], "-l") == 0) {
        for (size_t i = 0; i < sizeof(sig_table) / sizeof(sig_table[0]); i++) {
            printf("%2d) SIG%-5s%s", sig_table[i].num, sig_table[i].name,
                   ((i + 1) % 4 == 0) ? "\n" : "  ");
        }
        putchar('\n');
        return 0;
    }

    if (strcmp(argv[idx], "-s") == 0) {
        idx++;
        if (idx >= argc) {
            fprintf(stderr, "kill: -s requires a signal\n");
            return 1;
        }
        sig = parse_signal(argv[idx++]);
        if (sig < 0) {
            fprintf(stderr, "kill: invalid signal '%s'\n", argv[idx - 1]);
            return 1;
        }
    } else if (argv[idx][0] == '-' && argv[idx][1] != '\0' && strcmp(argv[idx], "--") != 0) {
        sig = parse_signal(argv[idx] + 1);
        if (sig < 0) {
            fprintf(stderr, "kill: invalid signal '%s'\n", argv[idx]);
            return 1;
        }
        idx++;
    }

    if (idx < argc && strcmp(argv[idx], "--") == 0) {
        idx++;
    }

    if (idx >= argc) {
        fprintf(stderr, "Usage: kill [-s SIG | -SIG] PID...\n");
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc; i++) {
        char *end = NULL;
        errno = 0;
        long pid = strtol(argv[i], &end, 10);
        if (errno != 0 || end == argv[i] || *end != '\0') {
            fprintf(stderr, "kill: invalid pid '%s'\n", argv[i]);
            rc = 1;
            continue;
        }
        if (kill((pid_t)pid, sig) < 0) {
            fprintf(stderr, "kill: (%ld): %s\n", pid, strerror(errno));
            rc = 1;
        }
    }
    return rc;
}
