#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define PING_DATA_BYTES 56
#define ICMP_HDR_LEN    8
#define ICMP_ECHO_REQ   8
#define ICMP_ECHO_REPLY 0

static uint16_t icmp_checksum(const uint8_t *buf, size_t len) {
    uint32_t sum = 0;
    size_t i = 0;
    while (i + 1 < len) {
        sum += ((uint32_t)buf[i] << 8) | (uint32_t)buf[i + 1];
        i += 2;
    }
    if (i < len) {
        sum += (uint32_t)buf[i] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffffU) + (sum >> 16);
    }
    return (uint16_t)(~sum);
}

static long long monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return (long long)ts.tv_sec * 1000000000LL + (long long)ts.tv_nsec;
}

static void print_usage(void) {
    fprintf(stderr, "Usage: ping [-c COUNT] [-W TIMEOUT] HOST\n");
}

int main(int argc, char **argv) {
    int count = 4;
    int timeout_s = 2;
    const char *host = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            count = atoi(argv[++i]);
            if (count <= 0) {
                fprintf(stderr, "ping: invalid count\n");
                return 1;
            }
        } else if (strcmp(argv[i], "-W") == 0 && i + 1 < argc) {
            timeout_s = atoi(argv[++i]);
            if (timeout_s <= 0) {
                fprintf(stderr, "ping: invalid timeout\n");
                return 1;
            }
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_usage();
            return 0;
        } else if (argv[i][0] == '-') {
            print_usage();
            return 1;
        } else {
            host = argv[i];
        }
    }

    if (!host) {
        print_usage();
        return 1;
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_RAW;
    hints.ai_protocol = IPPROTO_ICMP;

    int grc = getaddrinfo(host, NULL, &hints, &res);
    if (grc != 0 || !res) {
        fprintf(stderr, "ping: %s: %s\n", host, gai_strerror(grc));
        return 1;
    }

    struct sockaddr_in dst;
    memcpy(&dst, res->ai_addr, sizeof(dst));
    freeaddrinfo(res);

    char ip_str[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &dst.sin_addr, ip_str, sizeof(ip_str));

    int sock = socket(AF_INET, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_ICMP);
    if (sock < 0) {
        perror("ping: socket");
        return 1;
    }

    uint16_t ident = (uint16_t)(getpid() & 0xffff);
    printf("PING %s (%s): %d data bytes\n", host, ip_str, PING_DATA_BYTES);

    int sent = 0;
    int received = 0;

    for (int seq = 1; seq <= count; seq++) {
        uint8_t pkt[ICMP_HDR_LEN + PING_DATA_BYTES];
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = ICMP_ECHO_REQ;
        pkt[1] = 0;
        uint16_t net_id = htons(ident);
        uint16_t net_seq = htons((uint16_t)seq);
        memcpy(pkt + 4, &net_id, 2);
        memcpy(pkt + 6, &net_seq, 2);
        for (size_t k = 0; k < PING_DATA_BYTES; k++) {
            pkt[ICMP_HDR_LEN + k] = (uint8_t)k;
        }
        uint16_t csum = htons(icmp_checksum(pkt, sizeof(pkt)));
        memcpy(pkt + 2, &csum, 2);

        long long t_start = monotonic_ns();
        if (sendto(sock, pkt, sizeof(pkt), 0, (struct sockaddr *)&dst, sizeof(dst)) !=
            (ssize_t)sizeof(pkt)) {
            perror("ping: sendto");
            continue;
        }
        sent++;

        long long deadline = t_start + (long long)timeout_s * 1000000000LL;
        int got_reply = 0;
        while (!got_reply) {
            long long rem_ns = deadline - monotonic_ns();
            if (rem_ns <= 0) {
                break;
            }
            int rem_ms = (int)(rem_ns / 1000000LL);
            if (rem_ms <= 0) {
                rem_ms = 1;
            }
            struct pollfd pfd = {.fd = sock, .events = POLLIN};
            int prc = poll(&pfd, 1, rem_ms);
            if (prc < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (prc == 0) {
                break;
            }

            uint8_t rx[1024];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            ssize_t n = recvfrom(sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &from_len);
            if (n < 20 + ICMP_HDR_LEN) {
                continue;
            }
            size_t ihl = (size_t)(rx[0] & 0x0fU) * 4U;
            if (ihl < 20 || (size_t)n < ihl + ICMP_HDR_LEN) {
                continue;
            }
            const uint8_t *icmp = rx + ihl;
            uint16_t r_id = 0, r_seq = 0;
            memcpy(&r_id, icmp + 4, 2);
            memcpy(&r_seq, icmp + 6, 2);
            if (icmp[0] == ICMP_ECHO_REPLY && ntohs(r_id) == ident && ntohs(r_seq) == (uint16_t)seq) {
                long long t_end = monotonic_ns();
                double rtt_ms = (double)(t_end - t_start) / 1000000.0;
                char from_str[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &from.sin_addr, from_str, sizeof(from_str));
                printf("%zu bytes from %s: icmp_seq=%d ttl=%u time=%.2f ms\n",
                       (size_t)n - ihl, from_str, seq, rx[8], rtt_ms);
                received++;
                got_reply = 1;
            }
        }

        if (seq < count) {
            sleep(1);
        }
    }

    close(sock);
    int loss = sent > 0 ? ((sent - received) * 100) / sent : 100;
    printf("\n--- %s ping statistics ---\n", host);
    printf("%d packets transmitted, %d packets received, %d%% packet loss\n",
           sent, received, loss);
    return received > 0 ? 0 : 1;
}
