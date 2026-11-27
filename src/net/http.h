#ifndef WINLINUX_NET_HTTP_H
#define WINLINUX_NET_HTTP_H

#include <stddef.h>
#include <stdint.h>

struct http_url {
    int is_https;
    char host[256];
    char port[16];
    char path[1024];
};

struct http_response_meta {
    int status_code;
    long long content_length; /* -1 if unknown */
    int chunked;
    char location[1024];
};

/* Parses an http:// or https:// URL into components. Returns 0 on success, -1 on error. */
int http_parse_url(const char *url, struct http_url *out);

/* Parses HTTP/1.x status line and headers from buf[0..len). Returns 0 on success, -1 on error. */
int http_parse_headers(const char *buf, size_t len, struct http_response_meta *out);

/* Resolves relative or absolute redirect Location against base into out. */
int http_resolve_redirect(const struct http_url *base, const char *location,
                          char *out, size_t out_sz);

#endif
