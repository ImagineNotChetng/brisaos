#define _GNU_SOURCE

#include "dhcp.h"
#include "nl.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_IFACE "eth0"
#define DISCOVER_TIMEOUT_MS 3000
#define MAX_DISCOVER_RETRIES 3

static volatile sig_atomic_t g_stop = 0;
static volatile sig_atomic_t g_renew = 0;

static void handle_sigterm(int sig) {
    (void)sig;
    g_stop = 1;
}

static void handle_sigusr1(int sig) {
    (void)sig;
    g_renew = 1;
}

static long long monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

static uint32_t generate_xid(const uint8_t mac[6]) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint32_t xid = (uint32_t)getpid() ^ (uint32_t)ts.tv_nsec ^ (uint32_t)ts.tv_sec;
    xid ^= ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) |
           ((uint32_t)mac[4] << 8) | (uint32_t)mac[5];
    return xid ? xid : 0x574c4448U;
}

/* Opens an AF_PACKET DGRAM socket bound to ifindex for IPv4 Ethernet frames. */
static int open_packet_socket(int ifindex) {
    int fd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, htons(ETH_P_IP));
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_ll sll;
    memset(&sll, 0, sizeof(sll));
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_IP);
    sll.sll_ifindex = ifindex;
    if (bind(fd, (struct sockaddr *)&sll, sizeof(sll)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int send_packet_bcast(int pkt_fd, int ifindex, const uint8_t *dhcp_msg, size_t dhcp_len) {
    uint8_t frame[1500];
    struct in_addr src = {0};
    struct in_addr dst;
    dst.s_addr = htonl(INADDR_BROADCAST);

    int frame_len = dhcp_wrap_udp_ip(src, DHCP_CLIENT_PORT, dst, DHCP_SERVER_PORT,
                                     dhcp_msg, dhcp_len, frame, sizeof(frame));
    if (frame_len < 0) {
        return -1;
    }

    struct sockaddr_ll sll;
    memset(&sll, 0, sizeof(sll));
    sll.sll_family = AF_PACKET;
    sll.sll_protocol = htons(ETH_P_IP);
    sll.sll_ifindex = ifindex;
    sll.sll_halen = 6;
    memset(sll.sll_addr, 0xff, 6);

    ssize_t sent = sendto(pkt_fd, frame, (size_t)frame_len, 0,
                          (struct sockaddr *)&sll, sizeof(sll));
    return sent == frame_len ? 0 : -1;
}

static int wait_dhcp_reply(int pkt_fd, uint32_t xid, const uint8_t mac[6],
                           uint8_t want_type1, uint8_t want_type2,
                           int timeout_ms, struct dhcp_lease *out) {
    long long deadline = monotonic_ms() + timeout_ms;
    uint8_t buf[2048];

    while (!g_stop) {
        long long rem = deadline - monotonic_ms();
        if (rem <= 0) {
            return 1; /* timeout */
        }
        struct pollfd pfd = {.fd = pkt_fd, .events = POLLIN};
        int prc = poll(&pfd, 1, (int)rem);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (prc == 0) {
            return 1;
        }

        ssize_t n = recv(pkt_fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            continue;
        }

        const uint8_t *payload = NULL;
        size_t payload_len = 0;
        if (dhcp_unwrap_udp_ip(buf, (size_t)n, DHCP_CLIENT_PORT, &payload, &payload_len) < 0) {
            continue;
        }
        if (dhcp_parse_reply(payload, payload_len, xid, mac, out) < 0) {
            continue;
        }
        if (out->msg_type == want_type1 || (want_type2 != 0 && out->msg_type == want_type2)) {
            return 0;
        }
    }
    return -1;
}

/* Performs a full DORA (DISCOVER -> OFFER -> REQUEST -> ACK) exchange over AF_PACKET. */
static int run_dora(int ifindex, const uint8_t mac[6], const char *hostname,
                    struct dhcp_lease *lease) {
    int pkt_fd = open_packet_socket(ifindex);
    if (pkt_fd < 0) {
        return -1;
    }

    int result = -1;
    for (int attempt = 0; attempt < MAX_DISCOVER_RETRIES && !g_stop; attempt++) {
        uint32_t xid = generate_xid(mac);
        uint8_t msg[576];
        int mlen = dhcp_build_discover(xid, mac, hostname, msg, sizeof(msg));
        if (mlen < 0 || send_packet_bcast(pkt_fd, ifindex, msg, (size_t)mlen) < 0) {
            continue;
        }

        struct dhcp_lease offer;
        if (wait_dhcp_reply(pkt_fd, xid, mac, DHCP_MSG_OFFER, 0, DISCOVER_TIMEOUT_MS, &offer) != 0) {
            continue;
        }
        if (offer.yiaddr.s_addr == 0) {
            continue;
        }

        struct in_addr zero = {0};
        mlen = dhcp_build_request(xid, mac, offer.yiaddr, offer.server_id, zero, 1,
                                  hostname, msg, sizeof(msg));
        if (mlen < 0 || send_packet_bcast(pkt_fd, ifindex, msg, (size_t)mlen) < 0) {
            continue;
        }

        struct dhcp_lease ack;
        int rc = wait_dhcp_reply(pkt_fd, xid, mac, DHCP_MSG_ACK, DHCP_MSG_NAK,
                                 DISCOVER_TIMEOUT_MS, &ack);
        if (rc == 0 && ack.msg_type == DHCP_MSG_ACK && ack.yiaddr.s_addr != 0) {
            if (ack.server_id.s_addr == 0) {
                ack.server_id = offer.server_id;
            }
            *lease = ack;
            result = 0;
            break;
        }
    }

    close(pkt_fd);
    return result;
}

/* Attempts unicast UDP renewal against server_id when already bound. */
static int run_renew_unicast(const uint8_t mac[6], const char *hostname,
                             struct dhcp_lease *lease) {
    if (lease->server_id.s_addr == 0) {
        return -1;
    }

    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }

    struct sockaddr_in local;
    memset(&local, 0, sizeof(local));
    local.sin_family = AF_INET;
    local.sin_port = htons(DHCP_CLIENT_PORT);
    local.sin_addr = lease->yiaddr;
    if (bind(fd, (struct sockaddr *)&local, sizeof(local)) < 0) {
        close(fd);
        return -1;
    }

    struct sockaddr_in srv;
    memset(&srv, 0, sizeof(srv));
    srv.sin_family = AF_INET;
    srv.sin_port = htons(DHCP_SERVER_PORT);
    srv.sin_addr = lease->server_id;

    uint32_t xid = generate_xid(mac);
    uint8_t msg[576];
    struct in_addr zero = {0};
    int mlen = dhcp_build_request(xid, mac, zero, zero, lease->yiaddr, 0,
                                  hostname, msg, sizeof(msg));
    if (mlen < 0 ||
        sendto(fd, msg, (size_t)mlen, 0, (struct sockaddr *)&srv, sizeof(srv)) != mlen) {
        close(fd);
        return -1;
    }

    long long deadline = monotonic_ms() + DISCOVER_TIMEOUT_MS;
    int result = -1;
    uint8_t rx[1024];
    while (!g_stop) {
        long long rem = deadline - monotonic_ms();
        if (rem <= 0) {
            break;
        }
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int prc = poll(&pfd, 1, (int)rem);
        if (prc <= 0) {
            if (prc < 0 && errno == EINTR) {
                continue;
            }
            break;
        }
        ssize_t n = recv(fd, rx, sizeof(rx), 0);
        if (n <= 0) {
            continue;
        }
        struct dhcp_lease ack;
        if (dhcp_parse_reply(rx, (size_t)n, xid, mac, &ack) == 0) {
            if (ack.msg_type == DHCP_MSG_ACK && ack.yiaddr.s_addr != 0) {
                if (ack.server_id.s_addr == 0) {
                    ack.server_id = lease->server_id;
                }
                *lease = ack;
                result = 0;
            }
            break;
        }
    }

    close(fd);
    return result;
}

static void write_lease_file(const char *ifname, const struct dhcp_lease *lease) {
    char path[128], tmp[144];
    snprintf(path, sizeof(path), "/run/dhcp-%s.lease", ifname);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);

    FILE *f = fopen(tmp, "w");
    if (!f) {
        return;
    }
    char ip[INET_ADDRSTRLEN], srv[INET_ADDRSTRLEN], gw[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &lease->yiaddr, ip, sizeof(ip));
    inet_ntop(AF_INET, &lease->server_id, srv, sizeof(srv));
    fprintf(f, "iface=%s\nip=%s\nprefix=%u\nserver=%s\nlease=%u\n",
            ifname, ip, lease->prefix_len, srv, lease->lease_time);
    if (lease->has_router && inet_ntop(AF_INET, &lease->router, gw, sizeof(gw))) {
        fprintf(f, "router=%s\n", gw);
    }
    for (size_t i = 0; i < lease->dns_count; i++) {
        char dns[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, &lease->dns[i], dns, sizeof(dns))) {
            fprintf(f, "dns=%s\n", dns);
        }
    }
    fclose(f);
    rename(tmp, path);
}

static int apply_lease(int nl_fd, int ifindex, const char *ifname, const struct dhcp_lease *lease,
                       int quiet) {
    if (nl_addr_set_ipv4(nl_fd, ifindex, lease->yiaddr, lease->prefix_len) < 0) {
        if (!quiet) {
            fprintf(stderr, "[ERR] dhcpc: failed to set IP on %s: %s\n", ifname, strerror(errno));
        }
        return -1;
    }
    if (lease->has_router) {
        if (nl_route_replace_default_v4(nl_fd, ifindex, lease->router) < 0 && !quiet) {
            fprintf(stderr, "[ERR] dhcpc: failed to set default route via %s: %s\n",
                    ifname, strerror(errno));
        }
    }
    write_lease_file(ifname, lease);
    if (lease->dns_count > 0 &&
        dhcp_write_resolv_conf("/run/resolv.conf", ifname, lease->dns, lease->dns_count) < 0 &&
        !quiet) {
        fprintf(stderr, "[ERR] dhcpc: failed to write /run/resolv.conf: %s\n", strerror(errno));
    }

    if (!quiet) {
        char ip[INET_ADDRSTRLEN], gw[INET_ADDRSTRLEN] = "none";
        inet_ntop(AF_INET, &lease->yiaddr, ip, sizeof(ip));
        if (lease->has_router) {
            inet_ntop(AF_INET, &lease->router, gw, sizeof(gw));
        }
        printf("[OK] dhcpc: %s leased %s/%u gw %s (lease %us)\n",
               ifname, ip, lease->prefix_len, gw, lease->lease_time);
        fflush(stdout);
    }
    return 0;
}

static void read_hostname(char *out, size_t out_sz) {
    out[0] = '\0';
    if (gethostname(out, out_sz - 1) == 0) {
        out[out_sz - 1] = '\0';
    }
}

/* Sleeps up to seconds while watching g_stop and g_renew. */
static void wait_seconds(uint32_t seconds) {
    long long end = monotonic_ms() + (long long)seconds * 1000LL;
    while (!g_stop && !g_renew) {
        long long rem = end - monotonic_ms();
        if (rem <= 0) {
            break;
        }
        int step = rem > 1000 ? 1000 : (int)rem;
        poll(NULL, 0, step);
    }
}

int main(int argc, char **argv) {
    const char *ifname = DEFAULT_IFACE;
    int one_shot = 0;
    int quiet = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-1") == 0) {
            one_shot = 1;
        } else if (strcmp(argv[i], "-q") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "-i") == 0 && i + 1 < argc) {
            ifname = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: dhcpc [-1] [-q] [-i IFACE]\n");
            return 0;
        } else {
            fprintf(stderr, "Usage: dhcpc [-1] [-q] [-i IFACE]\n");
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigterm;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = handle_sigusr1;
    sigaction(SIGUSR1, &sa, NULL);

    int nl_fd = nl_open_route();
    if (nl_fd < 0) {
        if (!quiet) {
            perror("[ERR] dhcpc: netlink");
        }
        return 1;
    }

    char hostname[65];
    read_hostname(hostname, sizeof(hostname));

    struct dhcp_lease active;
    memset(&active, 0, sizeof(active));
    int has_lease = 0;

    while (!g_stop) {
        struct net_link_info link;
        if (nl_get_link_info(nl_fd, ifname, &link) < 0 || !link.has_mac) {
            if (one_shot) {
                if (!quiet) {
                    fprintf(stderr, "[ERR] dhcpc: interface '%s' unavailable\n", ifname);
                }
                close(nl_fd);
                return 1;
            }
            wait_seconds(2);
            continue;
        }

        if (!(link.flags & IFF_UP)) {
            nl_link_set_up(nl_fd, link.index, 1);
        }

        struct dhcp_lease lease;
        int rc = -1;
        if (has_lease && !g_renew) {
            rc = run_renew_unicast(link.mac, hostname, &lease);
        }
        g_renew = 0;
        if (rc != 0) {
            rc = run_dora(link.index, link.mac, hostname, &lease);
        }

        if (rc == 0) {
            if (apply_lease(nl_fd, link.index, ifname, &lease, quiet) == 0) {
                active = lease;
                has_lease = 1;
            }
            if (one_shot) {
                close(nl_fd);
                return has_lease ? 0 : 1;
            }
            uint32_t wait_s = active.t1 > 30 ? active.t1 : 30;
            wait_seconds(wait_s);
        } else {
            has_lease = 0;
            if (one_shot) {
                if (!quiet) {
                    fprintf(stderr, "[ERR] dhcpc: lease failed on %s\n", ifname);
                }
                close(nl_fd);
                return 1;
            }
            wait_seconds(5);
        }
    }

    close(nl_fd);
    return 0;
}
