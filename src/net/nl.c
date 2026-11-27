#define _GNU_SOURCE

#include "nl.h"

#include <errno.h>
#include <linux/if_addr.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define NL_RX_BUF 8192

typedef int (*nl_cb_t)(const struct nlmsghdr *h, void *ctx);

struct link_dump_ctx {
    struct net_link_info *out;
    size_t max_count;
    size_t count;
};

struct addr_dump_ctx {
    int ifindex;
    struct net_ipv4_addr *out;
    size_t max_count;
    size_t count;
};

static uint32_t g_nl_seq = 1;

/* Appends a rtattr attribute to a netlink request message. */
static int nl_add_attr(struct nlmsghdr *nh, size_t max_len, int type, const void *data, size_t len) {
    size_t rta_len = RTA_LENGTH(len);
    size_t aligned = NLMSG_ALIGN(nh->nlmsg_len);
    if (aligned + RTA_ALIGN(rta_len) > max_len) {
        errno = ENOBUFS;
        return -1;
    }
    struct rtattr *rta = (struct rtattr *)((char *)nh + aligned);
    rta->rta_type = (unsigned short)type;
    rta->rta_len = (unsigned short)rta_len;
    if (len > 0 && data != NULL) {
        memcpy(RTA_DATA(rta), data, len);
    }
    nh->nlmsg_len = (unsigned int)(aligned + RTA_ALIGN(rta_len));
    return 0;
}

/* Sends a netlink request and reads responses until DONE or ACK. */
static int nl_talk(int fd, struct nlmsghdr *req, nl_cb_t cb, void *ctx) {
    req->nlmsg_seq = g_nl_seq++;
    req->nlmsg_pid = 0;

    if (send(fd, req, req->nlmsg_len, 0) < 0) {
        return -1;
    }

    char buf[NL_RX_BUF];
    int expect_multi = (req->nlmsg_flags & NLM_F_DUMP) != 0;

    while (1) {
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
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
                    errno = EPROTO;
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

int nl_open_route(void) {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_nl sa;
    memset(&sa, 0, sizeof(sa));
    sa.nl_family = AF_NETLINK;
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int collect_link_cb(const struct nlmsghdr *h, void *ctx) {
    struct link_dump_ctx *dc = (struct link_dump_ctx *)ctx;
    if (h->nlmsg_type != RTM_NEWLINK || dc->count >= dc->max_count) {
        return 0;
    }
    if (h->nlmsg_len < NLMSG_LENGTH(sizeof(struct ifinfomsg))) {
        return 0;
    }

    const struct ifinfomsg *ifi = (const struct ifinfomsg *)NLMSG_DATA(h);
    struct net_link_info *info = &dc->out[dc->count];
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
        } else if (rta->rta_type == IFLA_ADDRESS && RTA_PAYLOAD(rta) >= 6) {
            memcpy(info->mac, RTA_DATA(rta), 6);
            info->has_mac = 1;
        }
    }

    dc->count++;
    return 0;
}

int nl_list_links(int fd, struct net_link_info *out, size_t max_count) {
    if (!out || max_count == 0) {
        errno = EINVAL;
        return -1;
    }
    struct {
        struct nlmsghdr nh;
        struct ifinfomsg ifi;
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifi));
    req.nh.nlmsg_type = RTM_GETLINK;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    req.ifi.ifi_family = AF_UNSPEC;

    struct link_dump_ctx dc = {out, max_count, 0};
    if (nl_talk(fd, &req.nh, collect_link_cb, &dc) < 0) {
        return -1;
    }
    return (int)dc.count;
}

int nl_get_link_info(int fd, const char *ifname, struct net_link_info *out) {
    if (!ifname || !out) {
        errno = EINVAL;
        return -1;
    }
    struct net_link_info links[NET_MAX_LINKS];
    int n = nl_list_links(fd, links, NET_MAX_LINKS);
    if (n < 0) {
        return -1;
    }
    for (int i = 0; i < n; i++) {
        if (strcmp(links[i].name, ifname) == 0) {
            *out = links[i];
            return 0;
        }
    }
    errno = ENODEV;
    return -1;
}

int nl_link_set_up(int fd, int ifindex, int up) {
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
    req.ifi.ifi_flags = up ? IFF_UP : 0;
    return nl_talk(fd, &req.nh, NULL, NULL);
}

static int collect_addr_cb(const struct nlmsghdr *h, void *ctx) {
    struct addr_dump_ctx *ac = (struct addr_dump_ctx *)ctx;
    if (h->nlmsg_type != RTM_NEWADDR || ac->count >= ac->max_count) {
        return 0;
    }
    if (h->nlmsg_len < NLMSG_LENGTH(sizeof(struct ifaddrmsg))) {
        return 0;
    }
    const struct ifaddrmsg *ifa = (const struct ifaddrmsg *)NLMSG_DATA(h);
    if (ifa->ifa_family != AF_INET || (int)ifa->ifa_index != ac->ifindex) {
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
        ac->out[ac->count].addr = *chosen;
        ac->out[ac->count].prefix = ifa->ifa_prefixlen;
        ac->count++;
    }
    return 0;
}

int nl_get_ipv4_addrs(int fd, int ifindex, struct net_ipv4_addr *out, size_t max_count) {
    if (!out || max_count == 0) {
        errno = EINVAL;
        return -1;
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

    struct addr_dump_ctx ac = {ifindex, out, max_count, 0};
    if (nl_talk(fd, &req.nh, collect_addr_cb, &ac) < 0) {
        return -1;
    }
    return (int)ac.count;
}

static int addr_op_v4(int fd, int ifindex, struct in_addr addr, uint8_t prefix, int op_flags,
                      uint16_t type) {
    struct {
        struct nlmsghdr nh;
        struct ifaddrmsg ifa;
        char attrs[128];
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.ifa));
    req.nh.nlmsg_type = type;
    req.nh.nlmsg_flags = (uint16_t)(NLM_F_REQUEST | NLM_F_ACK | op_flags);
    req.ifa.ifa_family = AF_INET;
    req.ifa.ifa_prefixlen = prefix;
    req.ifa.ifa_scope = (ntohl(addr.s_addr) >> 24) == 127 ? RT_SCOPE_HOST : RT_SCOPE_UNIVERSE;
    req.ifa.ifa_index = (unsigned int)ifindex;

    if (nl_add_attr(&req.nh, sizeof(req), IFA_LOCAL, &addr, sizeof(addr)) < 0 ||
        nl_add_attr(&req.nh, sizeof(req), IFA_ADDRESS, &addr, sizeof(addr)) < 0) {
        return -1;
    }
    if (type == RTM_NEWADDR && prefix < 31) {
        uint32_t mask = prefix == 0 ? 0U : (~0U << (32 - prefix));
        struct in_addr brd;
        brd.s_addr = addr.s_addr | htonl(~mask);
        if (nl_add_attr(&req.nh, sizeof(req), IFA_BROADCAST, &brd, sizeof(brd)) < 0) {
            return -1;
        }
    }
    return nl_talk(fd, &req.nh, NULL, NULL);
}

int nl_addr_flush_ipv4(int fd, int ifindex) {
    struct net_ipv4_addr addrs[NET_MAX_ADDRS];
    int n = nl_get_ipv4_addrs(fd, ifindex, addrs, NET_MAX_ADDRS);
    if (n < 0) {
        return -1;
    }
    for (int i = 0; i < n; i++) {
        if (addr_op_v4(fd, ifindex, addrs[i].addr, addrs[i].prefix, 0, RTM_DELADDR) < 0) {
            return -1;
        }
    }
    return 0;
}

int nl_addr_set_ipv4(int fd, int ifindex, struct in_addr addr, uint8_t prefix) {
    struct net_ipv4_addr existing[NET_MAX_ADDRS];
    int n = nl_get_ipv4_addrs(fd, ifindex, existing, NET_MAX_ADDRS);
    if (n < 0) {
        return -1;
    }
    if (n == 1 && existing[0].addr.s_addr == addr.s_addr && existing[0].prefix == prefix) {
        return 0;
    }
    for (int i = 0; i < n; i++) {
        if (addr_op_v4(fd, ifindex, existing[i].addr, existing[i].prefix, 0, RTM_DELADDR) < 0) {
            return -1;
        }
    }
    return addr_op_v4(fd, ifindex, addr, prefix, NLM_F_CREATE | NLM_F_REPLACE, RTM_NEWADDR);
}

int nl_route_replace_default_v4(int fd, int ifindex, struct in_addr gw) {
    struct {
        struct nlmsghdr nh;
        struct rtmsg rtm;
        char attrs[128];
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.rtm));
    req.nh.nlmsg_type = RTM_NEWROUTE;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_REPLACE;
    req.rtm.rtm_family = AF_INET;
    req.rtm.rtm_table = RT_TABLE_MAIN;
    req.rtm.rtm_protocol = RTPROT_BOOT;
    req.rtm.rtm_scope = RT_SCOPE_UNIVERSE;
    req.rtm.rtm_type = RTN_UNICAST;

    uint32_t oif = (uint32_t)ifindex;
    if (nl_add_attr(&req.nh, sizeof(req), RTA_GATEWAY, &gw, sizeof(gw)) < 0 ||
        nl_add_attr(&req.nh, sizeof(req), RTA_OIF, &oif, sizeof(oif)) < 0) {
        return -1;
    }
    return nl_talk(fd, &req.nh, NULL, NULL);
}

int nl_route_del_default_v4(int fd, int ifindex) {
    struct {
        struct nlmsghdr nh;
        struct rtmsg rtm;
        char attrs[64];
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.rtm));
    req.nh.nlmsg_type = RTM_DELROUTE;
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK;
    req.rtm.rtm_family = AF_INET;
    req.rtm.rtm_table = RT_TABLE_MAIN;
    req.rtm.rtm_protocol = RTPROT_UNSPEC;
    req.rtm.rtm_scope = RT_SCOPE_NOWHERE;
    req.rtm.rtm_type = RTN_UNSPEC;

    uint32_t oif = (uint32_t)ifindex;
    if (nl_add_attr(&req.nh, sizeof(req), RTA_OIF, &oif, sizeof(oif)) < 0) {
        return -1;
    }
    int rc = nl_talk(fd, &req.nh, NULL, NULL);
    if (rc < 0 && errno == ESRCH) {
        return 0;
    }
    return rc;
}
