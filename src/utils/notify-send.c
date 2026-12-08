#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static void usage(void) {
    printf("Usage: notify-send [-u low|normal|critical] [-t MS] [-a APP] [-i ICON] "
           "[-s SOCKET] SUMMARY [BODY]\n");
}

/* Copies src into dst replacing control characters (TAB/CR/LF) with spaces. */
static void sanitize_field(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    for (size_t i = 0; src[i] != '\0' && j + 1 < dst_sz; i++) {
        char c = src[i];
        if (c == '\t' || c == '\n' || c == '\r') {
            c = ' ';
        }
        dst[j++] = c;
    }
    dst[j] = '\0';
}

int main(int argc, char **argv) {
    const char *urgency = "normal";
    int timeout_ms = 0;
    const char *app = "notify-send";
    const char *icon = "bell";
    const char *sock_override = NULL;
    const char *summary = NULL;
    const char *body = "";

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "-u") == 0 && i + 1 < argc) {
            urgency = argv[++i];
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-a") == 0 && i + 1 < argc) {
            app = argv[++i];
        } else if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
            icon = argv[++i];
        } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            sock_override = argv[++i];
        } else if (argv[i][0] == '-') {
            usage();
            return 1;
        } else if (!summary) {
            summary = argv[i];
        } else {
            body = argv[i];
        }
    }

    if (!summary || !summary[0]) {
        usage();
        return 1;
    }

    char sock_path[108];
    if (sock_override && sock_override[0]) {
        snprintf(sock_path, sizeof(sock_path), "%s", sock_override);
    } else {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        if (rt && rt[0]) {
            snprintf(sock_path, sizeof(sock_path), "%s/notify.sock", rt);
        } else {
            snprintf(sock_path, sizeof(sock_path), "/run/user/0/notify.sock");
        }
    }

    char app_s[96], icon_s[64], sum_s[256], body_s[384];
    sanitize_field(app, app_s, sizeof(app_s));
    sanitize_field(icon, icon_s, sizeof(icon_s));
    sanitize_field(summary, sum_s, sizeof(sum_s));
    sanitize_field(body, body_s, sizeof(body_s));

    char msg[1024];
    int mlen = snprintf(msg, sizeof(msg), "NOTIFY %s %d %s\t%s\t%s\t%s\n", urgency, timeout_ms,
                        app_s, icon_s, sum_s, body_s);
    if (mlen <= 0 || (size_t)mlen >= sizeof(msg)) {
        fprintf(stderr, "notify-send: message too long\n");
        return 1;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        fprintf(stderr, "notify-send: socket failed: %s\n", strerror(errno));
        return 1;
    }
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        fprintf(stderr, "notify-send: connect '%s' failed: %s\n", sock_path, strerror(errno));
        close(fd);
        return 1;
    }

    size_t sent = 0;
    while (sent < (size_t)mlen) {
        ssize_t n = write(fd, msg + sent, (size_t)mlen - sent);
        if (n <= 0) {
            fprintf(stderr, "notify-send: write failed: %s\n", strerror(errno));
            close(fd);
            return 1;
        }
        sent += (size_t)n;
    }

    char resp[128];
    ssize_t r = read(fd, resp, sizeof(resp) - 1);
    close(fd);
    if (r <= 0) {
        fprintf(stderr, "notify-send: no response from notification daemon\n");
        return 1;
    }
    resp[r] = '\0';
    if (strncmp(resp, "OK", 2) != 0) {
        fprintf(stderr, "notify-send: %s", resp);
        return 1;
    }
    return 0;
}
