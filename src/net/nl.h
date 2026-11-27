#ifndef WINLINUX_NET_NL_H
#define WINLINUX_NET_NL_H

#include <arpa/inet.h>
#include <linux/if.h>
#include <stddef.h>
#include <stdint.h>

#define NET_MAX_LINKS 32
#define NET_MAX_ADDRS 16

struct net_link_info {
    int index;
    unsigned int flags;
    unsigned short type;
    unsigned int mtu;
    uint8_t operstate;
    uint8_t mac[6];
    int has_mac;
    char name[IFNAMSIZ];
};

struct net_ipv4_addr {
    struct in_addr addr;
    uint8_t prefix;
};

/* Opens and binds a NETLINK_ROUTE socket. Returns fd or -1 on error. */
int nl_open_route(void);

/* Lists all network interfaces via RTM_GETLINK. Returns count or -1 on error. */
int nl_list_links(int fd, struct net_link_info *out, size_t max_count);

/* Fetches a single interface by name. Returns 0 on success, -1 if not found/error. */
int nl_get_link_info(int fd, const char *ifname, struct net_link_info *out);

/* Brings interface up (up != 0) or down (up == 0). Returns 0 on success, -1 on error. */
int nl_link_set_up(int fd, int ifindex, int up);

/* Lists IPv4 addresses on ifindex. Returns count or -1 on error. */
int nl_get_ipv4_addrs(int fd, int ifindex, struct net_ipv4_addr *out, size_t max_count);

/* Removes all IPv4 addresses on ifindex. Returns 0 on success, -1 on error. */
int nl_addr_flush_ipv4(int fd, int ifindex);

/* Adds or replaces an IPv4 address on ifindex. Returns 0 on success, -1 on error. */
int nl_addr_set_ipv4(int fd, int ifindex, struct in_addr addr, uint8_t prefix);

/* Sets or replaces the IPv4 default gateway on ifindex. Returns 0 on success, -1 on error. */
int nl_route_replace_default_v4(int fd, int ifindex, struct in_addr gw);

/* Deletes the IPv4 default route on ifindex if present. Returns 0 on success, -1 on error. */
int nl_route_del_default_v4(int fd, int ifindex);

#endif
