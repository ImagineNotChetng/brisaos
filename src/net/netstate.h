#ifndef WINLINUX_NET_STATE_H
#define WINLINUX_NET_STATE_H

#include <arpa/inet.h>
#include <linux/if.h>
#include <stddef.h>
#include <stdint.h>

#define NET_RUN_DIR "/run/net"
#define NET_CTL_SOCK "/run/net/ctl"
#define NET_MAX_IFACES 16

enum net_iface_state {
    NET_STATE_DOWN = 0,
    NET_STATE_NO_CARRIER = 1,
    NET_STATE_CONFIGURING = 2,
    NET_STATE_ONLINE = 3,
};

struct net_iface_status {
    int ifindex;
    char name[IFNAMSIZ];
    int is_loopback;
    int admin_up;
    int carrier;
    enum net_iface_state state;
    unsigned int mtu;
    uint8_t mac[6];
    int has_mac;
    char ip_cidr[32];
    char gateway[INET_ADDRSTRLEN];
    char dns[INET_ADDRSTRLEN];
};

/* Returns a lowercase state string ("down", "no-carrier", "configuring", "online"). */
const char *net_state_name(enum net_iface_state st);

/* Computes interface state from flags and whether an IPv4 address is assigned. */
enum net_iface_state net_compute_state(int is_loopback, int admin_up, int carrier, int has_ip);

/* Formats a key=value status file for one interface into out. Returns chars written or -1. */
int net_format_iface_file(const struct net_iface_status *st, char *out, size_t out_sz);

/* Formats a human-readable multi-interface summary for netctl status. */
int net_format_summary(const struct net_iface_status *list, size_t count,
                       char *out, size_t out_sz);

/* Parses a netctl control command ("STATUS", "UP <if>", "DOWN <if>", "RENEW <if>"). */
int net_parse_ctl_cmd(const char *line, char *cmd_out, size_t cmd_sz,
                      char *if_out, size_t if_sz);

#endif
