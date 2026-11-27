#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>

int main(int argc, char **argv) {
    if (argc != 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        fprintf(stderr, "Usage: nslookup HOST\n");
        return argc == 2 ? 0 : 1;
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    struct addrinfo *res = NULL;
    int rc = getaddrinfo(argv[1], NULL, &hints, &res);
    if (rc != 0) {
        fprintf(stderr, "nslookup: %s: %s\n", argv[1], gai_strerror(rc));
        return 1;
    }

    printf("Name: %s\n", argv[1]);
    for (struct addrinfo *p = res; p != NULL; p = p->ai_next) {
        char buf[INET6_ADDRSTRLEN];
        const void *addr = NULL;
        if (p->ai_family == AF_INET) {
            addr = &((const struct sockaddr_in *)p->ai_addr)->sin_addr;
        } else if (p->ai_family == AF_INET6) {
            addr = &((const struct sockaddr_in6 *)p->ai_addr)->sin6_addr;
        }
        if (addr && inet_ntop(p->ai_family, addr, buf, sizeof(buf))) {
            printf("Address: %s\n", buf);
        }
    }

    freeaddrinfo(res);
    return 0;
}
