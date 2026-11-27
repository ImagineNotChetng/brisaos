#define _POSIX_C_SOURCE 200809L

#include "http.h"

#include <errno.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define MAX_REDIRECTS 5
#define HDR_BUF_MAX   8192

static int tcp_connect(const char *host, const char *port) {
    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    int rc = getaddrinfo(host, port, &hints, &res);
    if (rc != 0 || !res) {
        fprintf(stderr, "fetch: %s: %s\n", host, gai_strerror(rc));
        return -1;
    }

    int sock = -1;
    for (struct addrinfo *p = res; p != NULL; p = p->ai_next) {
        sock = socket(p->ai_family, p->ai_socktype | SOCK_CLOEXEC, p->ai_protocol);
        if (sock < 0) {
            continue;
        }
        if (connect(sock, p->ai_addr, p->ai_addrlen) == 0) {
            break;
        }
        close(sock);
        sock = -1;
    }
    freeaddrinfo(res);
    if (sock < 0) {
        perror("fetch: connect");
    }
    return sock;
}

static int send_all(int fd, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, buf + sent, len - sent, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        sent += (size_t)n;
    }
    return 0;
}

struct stream_buf {
    int fd;
    char pre[HDR_BUF_MAX];
    size_t pre_pos;
    size_t pre_len;
};

/* Reads up to len bytes from pre-buffered header tail, then directly from socket. */
static ssize_t stream_read(struct stream_buf *sb, void *out, size_t len) {
    if (sb->pre_pos < sb->pre_len) {
        size_t avail = sb->pre_len - sb->pre_pos;
        size_t take = avail < len ? avail : len;
        memcpy(out, sb->pre + sb->pre_pos, take);
        sb->pre_pos += take;
        return (ssize_t)take;
    }
    ssize_t n;
    do {
        n = recv(sb->fd, out, len, 0);
    } while (n < 0 && errno == EINTR);
    return n;
}

static int stream_read_line(struct stream_buf *sb, char *line, size_t max_len) {
    size_t pos = 0;
    while (pos + 1 < max_len) {
        char c;
        ssize_t n = stream_read(sb, &c, 1);
        if (n <= 0) {
            return -1;
        }
        if (c == '\n') {
            if (pos > 0 && line[pos - 1] == '\r') {
                pos--;
            }
            line[pos] = '\0';
            return 0;
        }
        line[pos++] = c;
    }
    return -1;
}

static int copy_chunked_body(struct stream_buf *sb, FILE *out) {
    char line[64];
    char buf[4096];

    while (1) {
        if (stream_read_line(sb, line, sizeof(line)) < 0) {
            return -1;
        }
        char *semi = strchr(line, ';');
        if (semi) {
            *semi = '\0';
        }
        char *end = NULL;
        unsigned long chunk_sz = strtoul(line, &end, 16);
        if (line[0] == '\0' || !end || *end != '\0') {
            return -1;
        }
        if (chunk_sz == 0) {
            return 0;
        }
        unsigned long rem = chunk_sz;
        while (rem > 0) {
            size_t want = rem < sizeof(buf) ? (size_t)rem : sizeof(buf);
            ssize_t n = stream_read(sb, buf, want);
            if (n <= 0) {
                return -1;
            }
            if (fwrite(buf, 1, (size_t)n, out) != (size_t)n) {
                return -1;
            }
            rem -= (unsigned long)n;
        }
        /* Consume trailing CRLF after chunk data. */
        if (stream_read_line(sb, line, sizeof(line)) < 0) {
            return -1;
        }
    }
}

static int copy_plain_body(struct stream_buf *sb, long long content_length, FILE *out) {
    char buf[4096];
    long long remaining = content_length;

    while (remaining != 0) {
        size_t want = sizeof(buf);
        if (remaining > 0 && (long long)want > remaining) {
            want = (size_t)remaining;
        }
        ssize_t n = stream_read(sb, buf, want);
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            return remaining > 0 ? -1 : 0;
        }
        if (fwrite(buf, 1, (size_t)n, out) != (size_t)n) {
            return -1;
        }
        if (remaining > 0) {
            remaining -= n;
        }
    }
    return 0;
}

static int fetch_once(const struct http_url *u, FILE *out, struct http_response_meta *meta_out) {
    if (u->is_https) {
        fprintf(stderr, "fetch: HTTPS not enabled yet (see roadmap 6.5)\n");
        return -1;
    }

    int sock = tcp_connect(u->host, u->port);
    if (sock < 0) {
        return -1;
    }

    char req[2048];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s:%s\r\n"
                        "User-Agent: WinLinux-fetch/1.0\r\n"
                        "Connection: close\r\n"
                        "\r\n",
                        u->path, u->host, u->port);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req) || send_all(sock, req, (size_t)rlen) < 0) {
        close(sock);
        return -1;
    }

    struct stream_buf sb;
    memset(&sb, 0, sizeof(sb));
    sb.fd = sock;

    size_t total = 0;
    const char *hdr_end = NULL;
    while (total < sizeof(sb.pre) - 1) {
        ssize_t n = recv(sock, sb.pre + total, sizeof(sb.pre) - 1 - total, 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            close(sock);
            return -1;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
        sb.pre[total] = '\0';
        hdr_end = strstr(sb.pre, "\r\n\r\n");
        if (hdr_end) {
            hdr_end += 4;
            break;
        }
    }

    if (!hdr_end) {
        fprintf(stderr, "fetch: malformed or oversized HTTP response headers\n");
        close(sock);
        return -1;
    }

    size_t hdr_len = (size_t)(hdr_end - sb.pre);
    if (http_parse_headers(sb.pre, hdr_len, meta_out) < 0) {
        fprintf(stderr, "fetch: failed to parse HTTP response\n");
        close(sock);
        return -1;
    }

    sb.pre_pos = hdr_len;
    sb.pre_len = total;

    int rc = 0;
    if (meta_out->status_code >= 300 && meta_out->status_code < 400 &&
        meta_out->location[0] != '\0') {
        close(sock);
        return 1; /* redirect */
    }
    if (meta_out->status_code < 200 || meta_out->status_code >= 300) {
        fprintf(stderr, "fetch: HTTP error %d\n", meta_out->status_code);
        close(sock);
        return -1;
    }

    if (meta_out->chunked) {
        rc = copy_chunked_body(&sb, out);
    } else {
        rc = copy_plain_body(&sb, meta_out->content_length, out);
    }
    close(sock);
    return rc == 0 ? 0 : -1;
}

int main(int argc, char **argv) {
    const char *out_path = NULL;
    const char *url = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            fprintf(stderr, "Usage: fetch [-o FILE] URL\n");
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Usage: fetch [-o FILE] URL\n");
            return 1;
        } else {
            url = argv[i];
        }
    }

    if (!url) {
        fprintf(stderr, "Usage: fetch [-o FILE] URL\n");
        return 1;
    }

    FILE *out_fp = stdout;
    int close_out = 0;
    if (out_path && strcmp(out_path, "-") != 0) {
        out_fp = fopen(out_path, "wb");
        if (!out_fp) {
            perror("fetch: fopen");
            return 1;
        }
        close_out = 1;
    }

    char cur_url[1536];
    snprintf(cur_url, sizeof(cur_url), "%s", url);

    int ok = 0;
    for (int hop = 0; hop <= MAX_REDIRECTS; hop++) {
        struct http_url u;
        if (http_parse_url(cur_url, &u) < 0) {
            fprintf(stderr, "fetch: invalid URL '%s'\n", cur_url);
            break;
        }
        struct http_response_meta meta;
        int rc = fetch_once(&u, out_fp, &meta);
        if (rc == 0) {
            ok = 1;
            break;
        }
        if (rc == 1) {
            char next_url[1536];
            if (http_resolve_redirect(&u, meta.location, next_url, sizeof(next_url)) < 0) {
                fprintf(stderr, "fetch: invalid redirect '%s'\n", meta.location);
                break;
            }
            snprintf(cur_url, sizeof(cur_url), "%s", next_url);
            continue;
        }
        break;
    }

    if (close_out) {
        if (fclose(out_fp) != 0) {
            ok = 0;
        }
    } else {
        fflush(stdout);
    }
    return ok ? 0 : 1;
}
