#define _POSIX_C_SOURCE 200809L

#include "netstate.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void print_usage(void) {
    fprintf(stderr, "Usage: netctl [status | up IFACE | down IFACE | renew IFACE]\n");
}

static int send_ctl(const char *cmd) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        perror("netctl: socket");
        return 1;
    }
    struct sockaddr_un un;
    memset(&un, 0, sizeof(un));
    un.sun_family = AF_UNIX;
    snprintf(un.sun_path, sizeof(un.sun_path), "%s", NET_CTL_SOCK);
    if (connect(fd, (struct sockaddr *)&un, sizeof(un)) < 0) {
        perror("netctl: connect " NET_CTL_SOCK);
        close(fd);
        return 1;
    }

    size_t len = strlen(cmd);
    if (write(fd, cmd, len) != (ssize_t)len) {
        perror("netctl: write");
        close(fd);
        return 1;
    }

    char buf[2048];
    ssize_t n;
    int first = 1;
    int err = 0;
    while ((n = read(fd, buf, sizeof(buf) - 1)) > 0) {
        buf[n] = '\0';
        if (first && strncmp(buf, "ERR ", 4) == 0) {
            err = 1;
        }
        first = 0;
        fputs(buf, err ? stderr : stdout);
    }
    close(fd);
    return err ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "status") == 0)) {
        return send_ctl("STATUS\n");
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        print_usage();
        return 0;
    }
    if (argc == 3) {
        const char *verb = NULL;
        if (strcmp(argv[1], "up") == 0) {
            verb = "UP";
        } else if (strcmp(argv[1], "down") == 0) {
            verb = "DOWN";
        } else if (strcmp(argv[1], "renew") == 0) {
            verb = "RENEW";
        }
        if (verb) {
            char cmd[64];
            snprintf(cmd, sizeof(cmd), "%s %s\n", verb, argv[2]);
            return send_ctl(cmd);
        }
    }
    print_usage();
    return 1;
}
