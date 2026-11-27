#define _POSIX_C_SOURCE 200809L

#include "http.h"

#include <errno.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <netdb.h>
#include <psa/crypto.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#define MAX_REDIRECTS   5
#define HDR_BUF_MAX     8192
#define DEFAULT_CA_FILE "/etc/ssl/certs/ca-certificates.crt"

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

struct tls_conn {
    int active;
    int fd;
    mbedtls_net_context net;
    mbedtls_entropy_context entropy;
    mbedtls_ctr_drbg_context ctr_drbg;
    mbedtls_x509_crt cacert;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
};

static void tls_conn_close(struct tls_conn *tc) {
    if (tc->active) {
        mbedtls_ssl_close_notify(&tc->ssl);
        mbedtls_ssl_free(&tc->ssl);
        mbedtls_ssl_config_free(&tc->conf);
        mbedtls_x509_crt_free(&tc->cacert);
        mbedtls_ctr_drbg_free(&tc->ctr_drbg);
        mbedtls_entropy_free(&tc->entropy);
        mbedtls_net_free(&tc->net);
        tc->active = 0;
        tc->fd = -1;
    } else if (tc->fd >= 0) {
        close(tc->fd);
        tc->fd = -1;
    }
}

static int tls_conn_open(struct tls_conn *tc, const char *host, const char *port,
                         int insecure, const char *ca_file) {
    memset(tc, 0, sizeof(*tc));
    tc->fd = -1;

    int sock = tcp_connect(host, port);
    if (sock < 0) {
        return -1;
    }

    psa_status_t psa = psa_crypto_init();
    if (psa != PSA_SUCCESS) {
        fprintf(stderr, "fetch: psa_crypto_init failed (%d)\n", (int)psa);
        close(sock);
        return -1;
    }

    mbedtls_net_init(&tc->net);
    mbedtls_entropy_init(&tc->entropy);
    mbedtls_ctr_drbg_init(&tc->ctr_drbg);
    mbedtls_x509_crt_init(&tc->cacert);
    mbedtls_ssl_init(&tc->ssl);
    mbedtls_ssl_config_init(&tc->conf);
    tc->net.fd = sock;
    tc->active = 1;

    const char *pers = "winlinux-fetch";
    int rc = mbedtls_ctr_drbg_seed(&tc->ctr_drbg, mbedtls_entropy_func, &tc->entropy,
                                   (const unsigned char *)pers, strlen(pers));
    if (rc != 0) {
        fprintf(stderr, "fetch: TLS RNG seed failed (-0x%04x)\n", -rc);
        tls_conn_close(tc);
        return -1;
    }

    rc = mbedtls_ssl_config_defaults(&tc->conf, MBEDTLS_SSL_IS_CLIENT,
                                     MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (rc != 0) {
        fprintf(stderr, "fetch: TLS config failed (-0x%04x)\n", -rc);
        tls_conn_close(tc);
        return -1;
    }

    if (insecure) {
        mbedtls_ssl_conf_authmode(&tc->conf, MBEDTLS_SSL_VERIFY_NONE);
    } else {
        const char *ca = ca_file ? ca_file : DEFAULT_CA_FILE;
        rc = mbedtls_x509_crt_parse_file(&tc->cacert, ca);
        if (rc < 0) {
            fprintf(stderr, "fetch: cannot load CA bundle %s (-0x%04x)\n", ca, -rc);
            tls_conn_close(tc);
            return -1;
        }
        mbedtls_ssl_conf_authmode(&tc->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&tc->conf, &tc->cacert, NULL);
    }

    mbedtls_ssl_conf_rng(&tc->conf, mbedtls_ctr_drbg_random, &tc->ctr_drbg);

    if ((rc = mbedtls_ssl_setup(&tc->ssl, &tc->conf)) != 0 ||
        (rc = mbedtls_ssl_set_hostname(&tc->ssl, host)) != 0) {
        fprintf(stderr, "fetch: TLS setup failed (-0x%04x)\n", -rc);
        tls_conn_close(tc);
        return -1;
    }

    mbedtls_ssl_set_bio(&tc->ssl, &tc->net, mbedtls_net_send, mbedtls_net_recv, NULL);

    while ((rc = mbedtls_ssl_handshake(&tc->ssl)) != 0) {
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE) {
            char errbuf[128];
            mbedtls_strerror(rc, errbuf, sizeof(errbuf));
            fprintf(stderr, "fetch: TLS handshake failed: %s (-0x%04x)\n", errbuf, -rc);
            tls_conn_close(tc);
            return -1;
        }
    }

    return 0;
}

static int conn_send_all(struct tls_conn *tc, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n;
        if (tc->active) {
            int rc = mbedtls_ssl_write(&tc->ssl, (const unsigned char *)buf + sent, len - sent);
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
                continue;
            }
            if (rc < 0) {
                return -1;
            }
            n = rc;
        } else {
            n = send(tc->fd, buf + sent, len - sent, 0);
            if (n < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return -1;
            }
        }
        sent += (size_t)n;
    }
    return 0;
}

static ssize_t conn_recv(struct tls_conn *tc, void *buf, size_t len) {
    if (tc->active) {
        while (1) {
            int rc = mbedtls_ssl_read(&tc->ssl, (unsigned char *)buf, len);
            if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE ||
                rc == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
                continue;
            }
            if (rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) {
                return 0;
            }
            if (rc < 0) {
                return -1;
            }
            return (ssize_t)rc;
        }
    }

    ssize_t n;
    do {
        n = recv(tc->fd, buf, len, 0);
    } while (n < 0 && errno == EINTR);
    return n;
}

struct stream_buf {
    struct tls_conn *tc;
    char pre[HDR_BUF_MAX];
    size_t pre_pos;
    size_t pre_len;
};

/* Reads up to len bytes from pre-buffered header tail, then from socket/TLS. */
static ssize_t stream_read(struct stream_buf *sb, void *out, size_t len) {
    if (sb->pre_pos < sb->pre_len) {
        size_t avail = sb->pre_len - sb->pre_pos;
        size_t take = avail < len ? avail : len;
        memcpy(out, sb->pre + sb->pre_pos, take);
        sb->pre_pos += take;
        return (ssize_t)take;
    }
    return conn_recv(sb->tc, out, len);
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

static int fetch_once(const struct http_url *u, int insecure, const char *ca_file,
                      FILE *out, struct http_response_meta *meta_out) {
    struct tls_conn tc;
    memset(&tc, 0, sizeof(tc));
    tc.fd = -1;

    if (u->is_https) {
        if (tls_conn_open(&tc, u->host, u->port, insecure, ca_file) < 0) {
            return -1;
        }
    } else {
        tc.fd = tcp_connect(u->host, u->port);
        if (tc.fd < 0) {
            return -1;
        }
    }

    char req[2048];
    int rlen = snprintf(req, sizeof(req),
                        "GET %s HTTP/1.1\r\n"
                        "Host: %s:%s\r\n"
                        "User-Agent: WinLinux-fetch/1.0\r\n"
                        "Connection: close\r\n"
                        "\r\n",
                        u->path, u->host, u->port);
    if (rlen <= 0 || (size_t)rlen >= sizeof(req) || conn_send_all(&tc, req, (size_t)rlen) < 0) {
        tls_conn_close(&tc);
        return -1;
    }

    struct stream_buf sb;
    memset(&sb, 0, sizeof(sb));
    sb.tc = &tc;

    size_t total = 0;
    const char *hdr_end = NULL;
    while (total < sizeof(sb.pre) - 1) {
        ssize_t n = conn_recv(&tc, sb.pre + total, sizeof(sb.pre) - 1 - total);
        if (n < 0) {
            tls_conn_close(&tc);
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
        tls_conn_close(&tc);
        return -1;
    }

    size_t hdr_len = (size_t)(hdr_end - sb.pre);
    if (http_parse_headers(sb.pre, hdr_len, meta_out) < 0) {
        fprintf(stderr, "fetch: failed to parse HTTP response\n");
        tls_conn_close(&tc);
        return -1;
    }

    sb.pre_pos = hdr_len;
    sb.pre_len = total;

    if (meta_out->status_code >= 300 && meta_out->status_code < 400 &&
        meta_out->location[0] != '\0') {
        tls_conn_close(&tc);
        return 1; /* redirect */
    }
    if (meta_out->status_code < 200 || meta_out->status_code >= 300) {
        fprintf(stderr, "fetch: HTTP error %d\n", meta_out->status_code);
        tls_conn_close(&tc);
        return -1;
    }

    int rc;
    if (meta_out->chunked) {
        rc = copy_chunked_body(&sb, out);
    } else {
        rc = copy_plain_body(&sb, meta_out->content_length, out);
    }
    tls_conn_close(&tc);
    return rc == 0 ? 0 : -1;
}

int main(int argc, char **argv) {
    const char *out_path = NULL;
    const char *ca_file = NULL;
    const char *url = NULL;
    int insecure = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else if (strcmp(argv[i], "-C") == 0 && i + 1 < argc) {
            ca_file = argv[++i];
        } else if (strcmp(argv[i], "-k") == 0 || strcmp(argv[i], "--insecure") == 0) {
            insecure = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            fprintf(stderr, "Usage: fetch [-k] [-C CAFILE] [-o FILE] URL\n");
            return 0;
        } else if (argv[i][0] == '-') {
            fprintf(stderr, "Usage: fetch [-k] [-C CAFILE] [-o FILE] URL\n");
            return 1;
        } else {
            url = argv[i];
        }
    }

    if (!url) {
        fprintf(stderr, "Usage: fetch [-k] [-C CAFILE] [-o FILE] URL\n");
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
        int rc = fetch_once(&u, insecure, ca_file, out_fp, &meta);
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
