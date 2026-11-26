#define _POSIX_C_SOURCE 200809L

#include "persistlog.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/klog.h>
#include <sys/stat.h>
#include <unistd.h>

static int write_all_fd(int fd, const char *buf, size_t len) {
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, buf + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        written += (size_t)n;
    }
    return 0;
}

int persistlog_rotate(const char *path, size_t max_bytes, int keep_count) {
    if (!path || max_bytes == 0 || keep_count < 1) {
        return -1;
    }

    struct stat st;
    if (stat(path, &st) < 0) {
        return errno == ENOENT ? 0 : -1;
    }
    if (st.st_size < 0 || (size_t)st.st_size < max_bytes) {
        return 0;
    }

    char src[512];
    char dst[512];

    if (snprintf(dst, sizeof(dst), "%s.%d", path, keep_count) < (int)sizeof(dst)) {
        unlink(dst);
    }

    for (int i = keep_count - 1; i >= 1; i--) {
        int sn = snprintf(src, sizeof(src), "%s.%d", path, i);
        int dn = snprintf(dst, sizeof(dst), "%s.%d", path, i + 1);
        if (sn > 0 && (size_t)sn < sizeof(src) && dn > 0 && (size_t)dn < sizeof(dst)) {
            rename(src, dst);
        }
    }

    if (snprintf(dst, sizeof(dst), "%s.1", path) >= (int)sizeof(dst)) {
        return -1;
    }
    if (rename(path, dst) < 0) {
        return -1;
    }
    return 1;
}

int persistlog_open_append(const char *path, size_t max_bytes, int keep_count) {
    if (!path) {
        return -1;
    }
    persistlog_rotate(path, max_bytes, keep_count);
    return open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
}

int persistlog_write_kmsg_snapshot(const char *path, size_t max_bytes, int keep_count) {
    int fd = persistlog_open_append(path, max_bytes, keep_count);
    if (fd < 0) {
        return -1;
    }

    int sz = klogctl(10, NULL, 0);
    if (sz <= 0) {
        sz = 16384;
    }

    char *buf = malloc((size_t)sz + 1);
    if (!buf) {
        close(fd);
        return -1;
    }

    int n = klogctl(3, buf, sz);
    if (n < 0) {
        free(buf);
        close(fd);
        return -1;
    }

    static const char header[] = "=== WinLinux kernel log ===\n";
    int rc = write_all_fd(fd, header, sizeof(header) - 1);
    if (rc == 0 && n > 0) {
        rc = write_all_fd(fd, buf, (size_t)n);
    }
    if (rc == 0 && (n == 0 || buf[n - 1] != '\n')) {
        rc = write_all_fd(fd, "\n", 1);
    }

    free(buf);
    fsync(fd);
    close(fd);
    return rc;
}
