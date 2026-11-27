#define _GNU_SOURCE

#include <arpa/inet.h>
#include <errno.h>
#include <linux/if.h>
#include <linux/if_addr.h>
#include <linux/if_arp.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define IP_MAX_LINKS 64
#define NL_BUF_SIZE 8192

struct link_info {
    int index;
    unsigned int flags;
    unsigned short type;
    unsigned int mtu;
    uint8_t operstate;
    uint8_t addr[8];
    size_t addr_len;
    char name[IFNAMSIZ];
};

struct link_list {
    struct link_info items[IP_MAX_LINKS];
    size_t count;
};

struct addr_dump_ctx {
    const struct link_list *links;
    int filter_index;
};

struct flush_ctx {
    int target_index;
    struct in_addr addrs[64];
    uint8_t prefixes[64];
    size_t count;
};

typedef int (*nl_msg_cb)(const struct nlmsghdr *h, void *ctx);

static uint32_t nl_seq = 1;

/* Opens and binds a NETLINK_ROUTE socket. Returns fd or -1 on error. */
static int nl_open(void) {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd < 0) {
        perror("ip: socket");
        return -1;
    }

    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        perror("ip: bind");
        close(fd);
        return -1;
    }
    return fd;
}

/* Appends a netlink attribute to nh if space allows. */
static int nl_add_attr(struct nlmsghdr *nh, size_t max_len, int type, const void *data, size_t len) {
    size_t rta_len = RTA_LENGTH(len);
    size_t aligned_nl = NLMSG_ALIGN(nh->nlmsg_len);
    if (aligned_nl + RTA_ALIGN(rta_len) > max_len) {
        errno = ENOBUFS;
        return -1;
    }
    struct rtattr *rta = (struct rtattr *)((char *)nh + aligned_nl);
    rta->rta_type = (unsigned short)type;
    rta->rta_len = (unsigned short)rta_len;
    if (len > 0 && data != NULL) {
        memcpy(RTA_DATA(rta), data, len);
    }
    nh->nlmsg_len = (unsigned int)(aligned_nl + RTA_ALIGN(rta_len));
    return 0;
}

/* Sends a netlink request and processes all reply messages until DONE or ACK. */
static int nl_talk(int fd, struct nlmsghdr *req, nl_msg_cb cb, void *ctx) {
    req->nlmsg_seq = nl_seq++;
    req->nlmsg_pid = 0;

    if (send(fd, req, req->nlmsg_len, 0) < 0) {
        perror("ip: send");
        return -1;
    }

    char buf[NL_BUF_SIZE];
    int expect_multi = (req->nlmsg_flags & NLM_F_DUMP) != 0;

    while (1) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("ip: recv");
            return -1;
        }
        if (n == 0) {
            return 0;
        }

        const struct nlmsghdr *h = (const struct nlmsghdr *)buf;
        int len = (int)n;
        for (; NLMSG_OK(h, len); h = NLMSG_NEXT(h, len)) {
            if (h->nlmsg_seq != req->nlmsg_seq) {
                continue;
            }
            if (h->nlmsg_type == NLMSG_DONE) {
                return 0;
            }
            if (h->nlmsg_type == NLMSG_ERROR) {
                const struct nlmsgerr *err = (const struct nlmsgerr *)NLMSG_DATA(h);
                if (h->nlmsg_len < NLMSG_LENGTH(sizeof(*err))) {
                    fprintf(stderr, "ip: truncated netlink error\n");
                    return -1;
                }
                if (err->error == 0) {
                    return 0;
                }
                errno = -err->error;
                return -1;
            }
            if (cb && cb(h, ctx) < 0) {
                return -1;
            }
            if (!expect_multi && !(h->nlmsg_flags & NLM_F_MULTI)) {
                return 0;
            }
        }
    }
}

/* Parses an IPv4 CIDR string (or plain IPv4 address with default_prefix). */
static int parse_ipv4_cidr(const char *s, int default_prefix, struct in_addr *addr,
                           uint8_t *prefix) {
    char buf[64];
    if (strlen(s) >= sizeof(buf)) {
        return -1;
    }
    snprintf(buf, sizeof(buf), "%s", s);

    char *slash = strchr(buf, '/');
    int pfx = default_prefix;
    if (slash) {
        *slash = '\0';
        char *end = NULL;
        long val = strtol(slash + 1, &end, 10);
        if (slash[1] == '\0' || !end || *end != '\0' || val < 0 || val > 32) {
            return -1;
        }
        pfx = (int)val;
    }

    if (inet_pton(AF_INET, buf, addr) != 1) {
        return -1;
    }
    *prefix = (uint8_t)pfx;
    return 0;
}

/* Collects RTM_NEWLINK records into a link_list. */
static int collect_link_cb(const struct nlmsghdr *h, void *ctx) {
    struct link_list *list = (struct link_list *)ctx;
    if (h->nlmsg_type != RTM_NEWLINK || list->count >= IP_MAX_LINKS) {
        return 0;
    }
    if (h->nlmsg_len < NLMSG_LENGTH(sizeof(struct ifinfomsg))) {
        return 0;
    }

    const struct ifinfomsg *ifi = (const struct ifinfomsg *)NLMSG_DATA(h);
    struct link_info *info = &list->items[list->count];
    memset(info, 0, sizeof(*info));
    info->index = ifi->ifi_index;
    info->flags = ifi->ifi_flags;
    info->type = ifi->ifi_type;

    int attr_len = (int)IFLA_PAYLOAD(h);
    const struct rtattr *rta = IFLA_RTA(ifi);
    for (; RTA_OK(rta, attr_len); rta = RTA_NEXT(rta, attr_len)) {
        if (rta->rta_type == IFLA_IFNAME) {
            snprintf(info->name, sizeof(info->name), "%s", (const char *)RTA_DATA(rta));
        } else if (rta->rta_type == IFLA_MTU && RTA_PAYLOAD(rta) >= sizeof(unsigned int)) {
            memcpy(&info->mtu, RTA_DATA(rta), sizeof(info->mtu));
        } else if (rta->rta_type == IFLA_OPERSTATE && RTA_PAYLOAD(rta) >= 1) {
            info->operstate = *(const uint8_t *)RTA_DATA(rta);
        } else if (rta->rta_type == IFLA_ADDRESS) {
            size_t len = RTA_PAYLOAD(rta);
            if (len > sizeof(info->addr)) {
                len = sizeof(info->addr);
            }
            memcpy(info->addr, RTA_DATA(rta), len);
            info->addr_len = len;
        }
    }

    list->count++;
    return 0;
}

/* Dumps all network interfaces via RTM_GETLINK. */
static int dump_links(int fd, struct link_list *list) {
    struct {
        struct nlmsghdr nh;
        struct ifinfomsg ifi;
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifi));
    req.nh.nlmsg_type = RTM_GETLINK;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    req.ifi.ifi_family = AF_UNSPEC;

    list->count = 0;
    return nl_talk(fd, &req.nh, collect_link_cb, list);
}

/* Finds a link by name in a dumped link_list. */
static const struct link_info *find_link_by_name(const struct link_list *list, const char *name) {
    for (size_t i = 0; i < list->count; i++) {
        if (strcmp(list->items[i].name, name) == 0) {
            return &list->items[i];
        }
    }
    return NULL;
}

/* Finds a link by ifindex in a dumped link_list. */
static const struct link_info *find_link_by_index(const struct link_list *list, int index) {
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i].index == index) {
            return &list->items[i];
        }
    }
    return NULL;
}

/* Resolves an interface name to its kernel ifindex via netlink. */
static int resolve_ifindex(int fd, const char *name) {
    struct link_list list;
    if (dump_links(fd, &list) < 0) {
        return -1;
    }
    const struct link_info *info = find_link_by_name(&list, name);
    if (!info) {
        fprintf(stderr, "ip: interface '%s' not found\n", name);
        return -1;
    }
    return info->index;
}

/* Returns a human-readable operational state string. */
static const char *operstate_name(uint8_t state) {
    switch (state) {
    case IF_OPER_NOTPRESENT:
        return "NOTPRESENT";
    case IF_OPER_DOWN:
        return "DOWN";
    case IF_OPER_LOWERLAYERDOWN:
        return "LOWERLAYERDOWN";
    case IF_OPER_TESTING:
        return "TESTING";
    case IF_OPER_DORMANT:
        return "DORMANT";
    case IF_OPER_UP:
        return "UP";
    default:
        return "UNKNOWN";
    }
}

/* Prints interface flags inside angle brackets. */
static void print_link_flags(unsigned int flags) {
    int first = 1;
    struct flag_map {
        unsigned int bit;
        const char *name;
    };
    static const struct flag_map map[] = {
        {IFF_LOOPBACK, "LOOPBACK"},
        {IFF_BROADCAST, "BROADCAST"},
        {IFF_POINTOPOINT, "POINTOPOINT"},
        {IFF_MULTICAST, "MULTICAST"},
        {IFF_NOARP, "NOARP"},
        {IFF_UP, "UP"},
        {IFF_LOWER_UP, "LOWER_UP"},
    };
    putchar('<');
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (flags & map[i].bit) {
            if (!first) {
                putchar(',');
            }
            fputs(map[i].name, stdout);
            first = 0;
        }
    }
    putchar('>');
}

/* Prints one link entry in iproute2-like format. */
static void print_link(const struct link_info *info) {
    printf("%d: %s: ", info->index, info->name);
    print_link_flags(info->flags);
    printf(" mtu %u state %s\n", info->mtu, operstate_name(info->operstate));

    const char *kind = info->type == ARPHRD_LOOPBACK ? "loopback" : "ether";
    printf("    link/%s", kind);
    if (info->addr_len > 0) {
        putchar(' ');
        for (size_t i = 0; i < info->addr_len; i++) {
            printf("%s%02x", i > 0 ? ":" : "", info->addr[i]);
        }
    }
    putchar('\n');
}

static int cmd_link_show(int fd, const char *filter_if) {
    struct link_list list;
    if (dump_links(fd, &list) < 0) {
        perror("ip: RTM_GETLINK");
        return 1;
    }

    int found = 0;
    for (size_t i = 0; i < list.count; i++) {
        if (filter_if && strcmp(list.items[i].name, filter_if) != 0) {
            continue;
        }
        print_link(&list.items[i]);
        found = 1;
    }
    if (filter_if && !found) {
        fprintf(stderr, "ip: interface '%s' not found\n", filter_if);
        return 1;
    }
    return 0;
}

static int cmd_link_set(int fd, int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: ip link set [dev] IFACE up|down\n");
        return 1;
    }

    int idx_arg = 0;
    if (strcmp(argv[0], "dev") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: ip link set [dev] IFACE up|down\n");
            return 1;
        }
        idx_arg = 1;
    }
    const char *ifname = argv[idx_arg];
    const char *state = argv[idx_arg + 1];

    int set_up = 0;
    if (strcmp(state, "up") == 0) {
        set_up = 1;
    } else if (strcmp(state, "down") == 0) {
        set_up = 0;
    } else {
        fprintf(stderr, "ip: unsupported link state '%s' (expected up or down)\n", state);
        return 1;
    }

    int ifindex = resolve_ifindex(fd, ifname);
    if (ifindex < 0) {
        return 1;
    }

    struct {
        struct nlmsghdr nh;
        struct ifinfomsg ifi;
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifi));
    req.nh.nlmsg_type = RTM_NEWLINK;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    req.ifi.ifi_family = AF_UNSPEC;
    req.ifi.ifi_index = ifindex;
    req.ifi.ifi_change = IFF_UP;
    req.ifi.ifi_flags = set_up ? IFF_UP : 0;

    if (nl_talk(fd, &req.nh, NULL, NULL) < 0) {
        perror("ip: link set");
        return 1;
    }
    return 0;
}

static const char *scope_name(uint8_t scope) {
    switch (scope) {
    case RT_SCOPE_UNIVERSE:
        return "global";
    case RT_SCOPE_SITE:
        return "site";
    case RT_SCOPE_LINK:
        return "link";
    case RT_SCOPE_HOST:
        return "host";
    default:
        return "nowhere";
    }
}

/* Prints one RTM_NEWADDR message if it matches the selected interface. */
static int print_addr_cb(const struct nlmsghdr *h, void *ctx) {
    const struct addr_dump_ctx *ac = (const struct addr_dump_ctx *)ctx;
    if (h->nlmsg_type != RTM_NEWADDR || h->nlmsg_len < NLMSG_LENGTH(sizeof(struct ifaddrmsg))) {
        return 0;
    }

    const struct ifaddrmsg *ifa = (const struct ifaddrmsg *)NLMSG_DATA(h);
    if (ac->filter_index > 0 && (int)ifa->ifa_index != ac->filter_index) {
        return 0;
    }
    if (ifa->ifa_family != AF_INET && ifa->ifa_family != AF_INET6) {
        return 0;
    }

    const void *local = NULL;
    const void *addr = NULL;
    const void *brd = NULL;
    int attr_len = (int)IFA_PAYLOAD(h);
    const struct rtattr *rta = IFA_RTA(ifa);
    size_t want_len = ifa->ifa_family == AF_INET ? 4 : 16;

    for (; RTA_OK(rta, attr_len); rta = RTA_NEXT(rta, attr_len)) {
        if (RTA_PAYLOAD(rta) < want_len) {
            continue;
        }
        if (rta->rta_type == IFA_LOCAL) {
            local = RTA_DATA(rta);
        } else if (rta->rta_type == IFA_ADDRESS) {
            addr = RTA_DATA(rta);
        } else if (rta->rta_type == IFA_BROADCAST) {
            brd = RTA_DATA(rta);
        }
    }

    const void *show = local ? local : addr;
    if (!show) {
        return 0;
    }

    char ip_str[INET6_ADDRSTRLEN];
    if (!inet_ntop(ifa->ifa_family, show, ip_str, sizeof(ip_str))) {
        return 0;
    }

    const struct link_info *link = find_link_by_index(ac->links, (int)ifa->ifa_index);
    const char *ifname = link ? link->name : "?";
    const char *fam = ifa->ifa_family == AF_INET ? "inet" : "inet6";

    printf("    %s %s/%u", fam, ip_str, ifa->ifa_prefixlen);
    if (brd && ifa->ifa_family == AF_INET) {
        char brd_str[INET_ADDRSTRLEN];
        if (inet_ntop(AF_INET, brd, brd_str, sizeof(brd_str))) {
            printf(" brd %s", brd_str);
        }
    }
    printf(" scope %s %s\n", scope_name(ifa->ifa_scope), ifname);
    return 0;
}

static int cmd_addr_show(int fd, const char *filter_if) {
    struct link_list links;
    if (dump_links(fd, &links) < 0) {
        perror("ip: RTM_GETLINK");
        return 1;
    }

    if (filter_if && !find_link_by_name(&links, filter_if)) {
        fprintf(stderr, "ip: interface '%s' not found\n", filter_if);
        return 1;
    }

    for (size_t i = 0; i < links.count; i++) {
        if (filter_if && strcmp(links.items[i].name, filter_if) != 0) {
            continue;
        }
        print_link(&links.items[i]);

        struct {
            struct nlmsghdr nh;
            struct ifaddrmsg ifa;
        } req;
        memset(&req, 0, sizeof(req));
        req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifa));
        req.nh.nlmsg_type = RTM_GETADDR;
        req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
        req.ifa.ifa_family = AF_UNSPEC;

        struct addr_dump_ctx ctx = {&links, links.items[i].index};
        if (nl_talk(fd, &req.nh, print_addr_cb, &ctx) < 0) {
            perror("ip: RTM_GETADDR");
            return 1;
        }
    }
    return 0;
}

static int send_addr_change(int fd, int ifindex, struct in_addr addr, uint8_t prefix, int add) {
    struct {
        struct nlmsghdr nh;
        struct ifaddrmsg ifa;
        char attrs[128];
    } req;
    memset(&req, 0, sizeof(req));

    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifa));
    req.nh.nlmsg_type = add ? RTM_NEWADDR : RTM_DELADDR;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    if (add) {
        req.nh.nlmsg_flags |= NLM_F_CREATE | NLM_F_EXCL;
    }

    req.ifa.ifa_family = AF_INET;
    req.ifa.ifa_prefixlen = prefix;
    req.ifa.ifa_scope = (ntohl(addr.s_addr) >> 24) == 127 ? RT_SCOPE_HOST : RT_SCOPE_UNIVERSE;
    req.ifa.ifa_index = (unsigned int)ifindex;

    if (nl_add_attr(&req.nh, sizeof(req), IFA_LOCAL, &addr, sizeof(addr)) < 0 ||
        nl_add_attr(&req.nh, sizeof(req), IFA_ADDRESS, &addr, sizeof(addr)) < 0) {
        return -1;
    }
    if (add && prefix < 31) {
        uint32_t mask = prefix == 0 ? 0U : (~0U << (32 - prefix));
        struct in_addr brd;
        brd.s_addr = addr.s_addr | htonl(~mask);
        if (nl_add_attr(&req.nh, sizeof(req), IFA_BROADCAST, &brd, sizeof(brd)) < 0) {
            return -1;
        }
    }

    return nl_talk(fd, &req.nh, NULL, NULL);
}

static int collect_flush_cb(const struct nlmsghdr *h, void *ctx) {
    struct flush_ctx *fc = (struct flush_ctx *)ctx;
    if (h->nlmsg_type != RTM_NEWADDR || h->nlmsg_len < NLMSG_LENGTH(sizeof(struct ifaddrmsg))) {
        return 0;
    }
    const struct ifaddrmsg *ifa = (const struct ifaddrmsg *)NLMSG_DATA(h);
    if (ifa->ifa_family != AF_INET || (int)ifa->ifa_index != fc->target_index) {
        return 0;
    }
    if (fc->count >= sizeof(fc->addrs) / sizeof(fc->addrs[0])) {
        return 0;
    }

    const struct in_addr *local = NULL;
    const struct in_addr *addr = NULL;
    int attr_len = (int)IFA_PAYLOAD(h);
    const struct rtattr *rta = IFA_RTA(ifa);
    for (; RTA_OK(rta, attr_len); rta = RTA_NEXT(rta, attr_len)) {
        if (RTA_PAYLOAD(rta) < sizeof(struct in_addr)) {
            continue;
        }
        if (rta->rta_type == IFA_LOCAL) {
            local = (const struct in_addr *)RTA_DATA(rta);
        } else if (rta->rta_type == IFA_ADDRESS) {
            addr = (const struct in_addr *)RTA_DATA(rta);
        }
    }
    const struct in_addr *chosen = local ? local : addr;
    if (chosen) {
        fc->addrs[fc->count] = *chosen;
        fc->prefixes[fc->count] = ifa->ifa_prefixlen;
        fc->count++;
    }
    return 0;
}

static int cmd_addr_mod(int fd, int argc, char **argv, const char *action) {
    if (strcmp(action, "flush") == 0) {
        if (argc < 1) {
            fprintf(stderr, "Usage: ip addr flush [dev] IFACE\n");
            return 1;
        }
        const char *ifname = strcmp(argv[0], "dev") == 0 ? (argc >= 2 ? argv[1] : NULL) : argv[0];
        if (!ifname) {
            fprintf(stderr, "Usage: ip addr flush [dev] IFACE\n");
            return 1;
        }
        int ifindex = resolve_ifindex(fd, ifname);
        if (ifindex < 0) {
            return 1;
        }
        struct {
            struct nlmsghdr nh;
            struct ifaddrmsg ifa;
        } req;
        memset(&req, 0, sizeof(req));
        req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifa));
        req.nh.nlmsg_type = RTM_GETADDR;
        req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
        req.ifa.ifa_family = AF_INET;

        struct flush_ctx fc;
        memset(&fc, 0, sizeof(fc));
        fc.target_index = ifindex;
        if (nl_talk(fd, &req.nh, collect_flush_cb, &fc) < 0) {
            perror("ip: RTM_GETADDR");
            return 1;
        }
        for (size_t i = 0; i < fc.count; i++) {
            if (send_addr_change(fd, ifindex, fc.addrs[i], fc.prefixes[i], 0) < 0) {
                perror("ip: addr flush");
                return 1;
            }
        }
        return 0;
    }

    if (argc < 3 || strcmp(argv[1], "dev") != 0) {
        fprintf(stderr, "Usage: ip addr %s IP/PREFIX dev IFACE\n", action);
        return 1;
    }

    struct in_addr addr;
    uint8_t prefix = 0;
    if (parse_ipv4_cidr(argv[0], 32, &addr, &prefix) < 0) {
        fprintf(stderr, "ip: invalid IPv4 address '%s'\n", argv[0]);
        return 1;
    }
    int ifindex = resolve_ifindex(fd, argv[2]);
    if (ifindex < 0) {
        return 1;
    }

    int add = strcmp(action, "add") == 0;
    if (send_addr_change(fd, ifindex, addr, prefix, add) < 0) {
        perror(add ? "ip: addr add" : "ip: addr del");
        return 1;
    }
    return 0;
}

static int print_route_cb(const struct nlmsghdr *h, void *ctx) {
    const struct link_list *links = (const struct link_list *)ctx;
    if (h->nlmsg_type != RTM_NEWROUTE || h->nlmsg_len < NLMSG_LENGTH(sizeof(struct rtmsg))) {
        return 0;
    }

    const struct rtmsg *rtm = (const struct rtmsg *)NLMSG_DATA(h);
    if (rtm->rtm_family != AF_INET || rtm->rtm_table != RT_TABLE_MAIN) {
        return 0;
    }

    const struct in_addr *dst = NULL;
    const struct in_addr *gw = NULL;
    const struct in_addr *prefsrc = NULL;
    uint32_t oif = 0;
    int has_oif = 0;

    int attr_len = (int)RTM_PAYLOAD(h);
    const struct rtattr *rta = RTM_RTA(rtm);
    for (; RTA_OK(rta, attr_len); rta = RTA_NEXT(rta, attr_len)) {
        if (rta->rta_type == RTA_DST && RTA_PAYLOAD(rta) >= sizeof(struct in_addr)) {
            dst = (const struct in_addr *)RTA_DATA(rta);
        } else if (rta->rta_type == RTA_GATEWAY && RTA_PAYLOAD(rta) >= sizeof(struct in_addr)) {
            gw = (const struct in_addr *)RTA_DATA(rta);
        } else if (rta->rta_type == RTA_PREFSRC && RTA_PAYLOAD(rta) >= sizeof(struct in_addr)) {
            prefsrc = (const struct in_addr *)RTA_DATA(rta);
        } else if (rta->rta_type == RTA_OIF && RTA_PAYLOAD(rta) >= sizeof(uint32_t)) {
            memcpy(&oif, RTA_DATA(rta), sizeof(oif));
            has_oif = 1;
        }
    }

    char buf[INET_ADDRSTRLEN];
    if (rtm->rtm_dst_len == 0) {
        fputs("default", stdout);
    } else if (dst && inet_ntop(AF_INET, dst, buf, sizeof(buf))) {
        printf("%s/%u", buf, rtm->rtm_dst_len);
    } else {
        return 0;
    }

    if (gw && inet_ntop(AF_INET, gw, buf, sizeof(buf))) {
        printf(" via %s", buf);
    }
    if (has_oif) {
        const struct link_info *link = find_link_by_index(links, (int)oif);
        printf(" dev %s", link ? link->name : "?");
    }
    if (rtm->rtm_protocol == RTPROT_KERNEL) {
        fputs(" proto kernel", stdout);
    }
    if (rtm->rtm_scope == RT_SCOPE_LINK) {
        fputs(" scope link", stdout);
    }
    if (prefsrc && inet_ntop(AF_INET, prefsrc, buf, sizeof(buf))) {
        printf(" src %s", buf);
    }
    putchar('\n');
    return 0;
}

static int cmd_route_show(int fd) {
    struct link_list links;
    if (dump_links(fd, &links) < 0) {
        perror("ip: RTM_GETLINK");
        return 1;
    }

    struct {
        struct nlmsghdr nh;
        struct rtmsg rtm;
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.rtm));
    req.nh.nlmsg_type = RTM_GETROUTE;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    req.rtm.rtm_family = AF_INET;
    req.rtm.rtm_table = RT_TABLE_MAIN;

    if (nl_talk(fd, &req.nh, print_route_cb, &links) < 0) {
        perror("ip: RTM_GETROUTE");
        return 1;
    }
    return 0;
}

static int cmd_route_mod(int fd, int argc, char **argv, const char *action) {
    if (argc < 1) {
        fprintf(stderr, "Usage: ip route %s default|DST/PREFIX [via GW] [dev IFACE]\n", action);
        return 1;
    }

    struct in_addr dst;
    uint8_t dst_prefix = 0;
    if (strcmp(argv[0], "default") == 0) {
        dst.s_addr = 0;
        dst_prefix = 0;
    } else if (parse_ipv4_cidr(argv[0], 32, &dst, &dst_prefix) < 0) {
        fprintf(stderr, "ip: invalid destination '%s'\n", argv[0]);
        return 1;
    }

    int has_gw = 0;
    struct in_addr gw;
    const char *ifname = NULL;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "via") == 0 && i + 1 < argc) {
            if (inet_pton(AF_INET, argv[++i], &gw) != 1) {
                fprintf(stderr, "ip: invalid gateway '%s'\n", argv[i]);
                return 1;
            }
            has_gw = 1;
        } else if (strcmp(argv[i], "dev") == 0 && i + 1 < argc) {
            ifname = argv[++i];
        } else {
            fprintf(stderr, "ip: unexpected route argument '%s'\n", argv[i]);
            return 1;
        }
    }

    int add = strcmp(action, "add") == 0;
    int replace = strcmp(action, "replace") == 0;
    int del = strcmp(action, "del") == 0;

    if ((add || replace) && !has_gw && !ifname) {
        fprintf(stderr, "ip: route %s requires 'via GW' or 'dev IFACE'\n", action);
        return 1;
    }

    int ifindex = 0;
    if (ifname) {
        ifindex = resolve_ifindex(fd, ifname);
        if (ifindex < 0) {
            return 1;
        }
    }

    struct {
        struct nlmsghdr nh;
        struct rtmsg rtm;
        char attrs[128];
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.rtm));
    req.nh.nlmsg_type = del ? RTM_DELROUTE : RTM_NEWROUTE;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    if (add) {
        req.nh.nlmsg_flags |= NLM_F_CREATE | NLM_F_EXCL;
    } else if (replace) {
        req.nh.nlmsg_flags |= NLM_F_CREATE | NLM_F_REPLACE;
    }

    req.rtm.rtm_family = AF_INET;
    req.rtm.rtm_dst_len = dst_prefix;
    req.rtm.rtm_table = RT_TABLE_MAIN;
    if (del) {
        req.rtm.rtm_protocol = RTPROT_UNSPEC;
        req.rtm.rtm_scope = RT_SCOPE_NOWHERE;
        req.rtm.rtm_type = RTN_UNSPEC;
    } else {
        req.rtm.rtm_protocol = RTPROT_BOOT;
        req.rtm.rtm_scope = has_gw ? RT_SCOPE_UNIVERSE : RT_SCOPE_LINK;
        req.rtm.rtm_type = RTN_UNICAST;
    }

    if (dst_prefix > 0 &&
        nl_add_attr(&req.nh, sizeof(req), RTA_DST, &dst, sizeof(dst)) < 0) {
        return 1;
    }
    if (has_gw && nl_add_attr(&req.nh, sizeof(req), RTA_GATEWAY, &gw, sizeof(gw)) < 0) {
        return 1;
    }
    if (ifindex > 0) {
        uint32_t oif = (uint32_t)ifindex;
        if (nl_add_attr(&req.nh, sizeof(req), RTA_OIF, &oif, sizeof(oif)) < 0) {
            return 1;
        }
    }

    if (nl_talk(fd, &req.nh, NULL, NULL) < 0) {
        perror(del ? "ip: route del" : "ip: route add");
        return 1;
    }
    return 0;
}

static void print_usage(void) {
    fprintf(stderr,
            "Usage:\n"
            "  ip link [show [IFACE]]\n"
            "  ip link set [dev] IFACE up|down\n"
            "  ip addr [show [IFACE]]\n"
            "  ip addr add|del IP/PREFIX dev IFACE\n"
            "  ip addr flush [dev] IFACE\n"
            "  ip route [show]\n"
            "  ip route add|replace|del default|DST/PREFIX [via GW] [dev IFACE]\n");
}

static int match_prefix(const char *arg, const char *full, const char *short_opt) {
    return strcmp(arg, full) == 0 || strcmp(arg, short_opt) == 0;
}

int main(int argc, char **argv) {
    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        print_usage();
        return argc < 2 ? 1 : 0;
    }

    const char *obj = argv[1];
    const char *sub = argc >= 3 ? argv[2] : "show";

    int fd = nl_open();
    if (fd < 0) {
        return 1;
    }

    int rc = 1;
    if (match_prefix(obj, "link", "l")) {
        if (strcmp(sub, "show") == 0 || strcmp(sub, "list") == 0) {
            const char *iface = argc >= 4 ? argv[3] : NULL;
            if (iface && strcmp(iface, "dev") == 0) {
                iface = argc >= 5 ? argv[4] : NULL;
            }
            rc = cmd_link_show(fd, iface);
        } else if (strcmp(sub, "set") == 0) {
            rc = cmd_link_set(fd, argc - 3, argv + 3);
        } else {
            print_usage();
        }
    } else if (match_prefix(obj, "addr", "a") || strcmp(obj, "address") == 0) {
        if (strcmp(sub, "show") == 0 || strcmp(sub, "list") == 0) {
            const char *iface = argc >= 4 ? argv[3] : NULL;
            if (iface && strcmp(iface, "dev") == 0) {
                iface = argc >= 5 ? argv[4] : NULL;
            }
            rc = cmd_addr_show(fd, iface);
        } else if (strcmp(sub, "add") == 0 || strcmp(sub, "del") == 0 ||
                   strcmp(sub, "flush") == 0) {
            rc = cmd_addr_mod(fd, argc - 3, argv + 3, sub);
        } else {
            print_usage();
        }
    } else if (match_prefix(obj, "route", "r")) {
        if (strcmp(sub, "show") == 0 || strcmp(sub, "list") == 0) {
            rc = cmd_route_show(fd);
        } else if (strcmp(sub, "add") == 0 || strcmp(sub, "replace") == 0 ||
                   strcmp(sub, "del") == 0) {
            rc = cmd_route_mod(fd, argc - 3, argv + 3, sub);
        } else {
            print_usage();
        }
    } else {
        print_usage();
    }

    close(fd);
    return rc;
}
