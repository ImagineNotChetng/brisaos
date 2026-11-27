#define _GNU_SOURCE

#include "dhcp.h"
#include "nl.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

/* Skips past the DNS QNAME at offset off inside pkt[0..len). Returns new offset or 0 on error. */
static size_t skip_qname(const uint8_t *pkt, size_t len, size_t off) {
    while (off < len) {
        uint8_t lab = pkt[off++];
        if (lab == 0) {
            return off;
        }
        if ((lab & 0xc0U) == 0xc0U) {
            return off < len ? off + 1 : 0;
        }
        if (off + lab > len) {
            return 0;
        }
        off += lab;
    }
    return 0;
}

static void run_mock_dns_server(int sock, struct in_addr answer_ip) {
    uint8_t req[512], resp[512];
    for (int i = 0; i < 6; i++) {
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        ssize_t n = recvfrom(sock, req, sizeof(req), 0, (struct sockaddr *)&cli, &clen);
        if (n < 12) {
            continue;
        }
        size_t qend = skip_qname(req, (size_t)n, 12);
        if (qend == 0 || qend + 4 > (size_t)n) {
            continue;
        }
        uint16_t qtype = (uint16_t)((req[qend] << 8) | req[qend + 1]);
        size_t qsec_end = qend + 4;
        if (qsec_end + 16 > sizeof(resp)) {
            continue;
        }

        memcpy(resp, req, qsec_end);
        resp[2] = (uint8_t)(0x81U | (req[2] & 0x01U)); /* QR=1, RD copied */
        resp[3] = 0x80;                                 /* RA=1, RCODE=0 */
        resp[4] = 0;
        resp[5] = 1; /* QDCOUNT=1 */
        resp[6] = 0;
        resp[7] = (qtype == 1) ? 1 : 0; /* ANCOUNT=1 for A, 0 for AAAA */
        resp[8] = 0;
        resp[9] = 0;
        resp[10] = 0;
        resp[11] = 0;

        size_t rlen = qsec_end;
        if (qtype == 1) {
            resp[rlen++] = 0xc0;
            resp[rlen++] = 0x0c; /* NAME pointer to offset 12 */
            resp[rlen++] = 0x00;
            resp[rlen++] = 0x01; /* TYPE A */
            resp[rlen++] = 0x00;
            resp[rlen++] = 0x01; /* CLASS IN */
            resp[rlen++] = 0x00;
            resp[rlen++] = 0x00;
            resp[rlen++] = 0x00;
            resp[rlen++] = 0x3c; /* TTL 60s */
            resp[rlen++] = 0x00;
            resp[rlen++] = 0x04; /* RDLENGTH 4 */
            memcpy(resp + rlen, &answer_ip.s_addr, 4);
            rlen += 4;
        }
        sendto(sock, resp, rlen, 0, (struct sockaddr *)&cli, clen);
    }
}

int main(void) {
    int ok = 1;
    int nl = nl_open_route();
    struct net_link_info lo;
    if (nl < 0 || nl_get_link_info(nl, "lo", &lo) < 0 || nl_link_set_up(nl, lo.index, 1) < 0) {
        printf("[FAIL] could not bring up lo\n");
        ok = 0;
    }
    if (nl >= 0) {
        close(nl);
    }

    struct in_addr ns, ans;
    inet_pton(AF_INET, "127.0.0.1", &ns);
    inet_pton(AF_INET, "10.20.30.40", &ans);

    if (dhcp_write_resolv_conf("/run/resolv.conf", "lo", &ns, 1) < 0) {
        printf("[FAIL] could not write /run/resolv.conf\n");
        ok = 0;
    }

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in srv;
    memset(&srv, 0, sizeof(srv));
    srv.sin_family = AF_INET;
    srv.sin_port = htons(53);
    srv.sin_addr = ns;
    if (sock < 0 || bind(sock, (struct sockaddr *)&srv, sizeof(srv)) < 0) {
        printf("[FAIL] could not bind 127.0.0.1:53\n");
        ok = 0;
    }

    pid_t child = -1;
    if (ok) {
        child = fork();
        if (child == 0) {
            run_mock_dns_server(sock, ans);
            _exit(0);
        }
    }
    if (sock >= 0) {
        close(sock);
    }

    if (ok && child > 0) {
        struct addrinfo hints, *res = NULL;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;

        int rc = getaddrinfo("hello.winlinux.test", NULL, &hints, &res);
        if (rc == 0 && res) {
            char ip[INET_ADDRSTRLEN];
            const struct sockaddr_in *sin = (const struct sockaddr_in *)res->ai_addr;
            if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip)) &&
                strcmp(ip, "10.20.30.40") == 0) {
                printf("[PASS] musl getaddrinfo resolved via /etc/resolv.conf (%s)\n", ip);
            } else {
                printf("[FAIL] unexpected resolved IP\n");
                ok = 0;
            }
            freeaddrinfo(res);
        } else {
            printf("[FAIL] getaddrinfo(hello.winlinux.test) failed: %s\n", gai_strerror(rc));
            ok = 0;
        }

        res = NULL;
        rc = getaddrinfo("localhost", NULL, &hints, &res);
        if (rc == 0 && res) {
            char ip[INET_ADDRSTRLEN];
            const struct sockaddr_in *sin = (const struct sockaddr_in *)res->ai_addr;
            if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip)) &&
                strcmp(ip, "127.0.0.1") == 0) {
                printf("[PASS] musl getaddrinfo resolved localhost via /etc/hosts\n");
            } else {
                printf("[FAIL] unexpected localhost IP\n");
                ok = 0;
            }
            freeaddrinfo(res);
        } else {
            printf("[FAIL] getaddrinfo(localhost) failed: %s\n", gai_strerror(rc));
            ok = 0;
        }

        kill(child, SIGTERM);
        waitpid(child, NULL, 0);
    }

    fflush(stdout);
    sync();
    reboot(RB_POWER_OFF);
    return ok ? 0 : 1;
}
