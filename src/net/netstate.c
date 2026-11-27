#include "netstate.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

const char *net_state_name(enum net_iface_state st) {
    switch (st) {
    case NET_STATE_NO_CARRIER:
        return "no-carrier";
    case NET_STATE_CONFIGURING:
        return "configuring";
    case NET_STATE_ONLINE:
        return "online";
    case NET_STATE_DOWN:
    default:
        return "down";
    }
}

enum net_iface_state net_compute_state(int is_loopback, int admin_up, int carrier, int has_ip) {
    if (!admin_up) {
        return NET_STATE_DOWN;
    }
    if (!is_loopback && !carrier) {
        return NET_STATE_NO_CARRIER;
    }
    if (has_ip) {
        return NET_STATE_ONLINE;
    }
    return NET_STATE_CONFIGURING;
}

int net_format_iface_file(const struct net_iface_status *st, char *out, size_t out_sz) {
    if (!st || !out || out_sz == 0) {
        return -1;
    }
    char mac_str[24] = "00:00:00:00:00:00";
    if (st->has_mac) {
        snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
                 st->mac[0], st->mac[1], st->mac[2], st->mac[3], st->mac[4], st->mac[5]);
    }
    int n = snprintf(out, out_sz,
                     "iface=%s\n"
                     "type=%s\n"
                     "state=%s\n"
                     "link=%s\n"
                     "carrier=%s\n"
                     "mtu=%u\n"
                     "mac=%s\n"
                     "ip=%s\n"
                     "gateway=%s\n"
                     "dns=%s\n",
                     st->name,
                     st->is_loopback ? "loopback" : "ethernet",
                     net_state_name(st->state),
                     st->admin_up ? "up" : "down",
                     st->carrier ? "up" : "down",
                     st->mtu,
                     mac_str,
                     st->ip_cidr[0] ? st->ip_cidr : "-",
                     st->gateway[0] ? st->gateway : "-",
                     st->dns[0] ? st->dns : "-");
    return (n > 0 && (size_t)n < out_sz) ? n : -1;
}

int net_format_summary(const struct net_iface_status *list, size_t count,
                       char *out, size_t out_sz) {
    if (!out || out_sz == 0) {
        return -1;
    }
    size_t pos = 0;
    int online = 0;
    for (size_t i = 0; i < count; i++) {
        if (!list[i].is_loopback && list[i].state == NET_STATE_ONLINE) {
            online = 1;
        }
    }

    int n = snprintf(out, out_sz, "connectivity=%s\n", online ? "online" : "offline");
    if (n < 0 || (size_t)n >= out_sz) {
        return -1;
    }
    pos = (size_t)n;

    for (size_t i = 0; i < count; i++) {
        const struct net_iface_status *st = &list[i];
        n = snprintf(out + pos, out_sz - pos, "%-8s %-12s ip=%-18s gw=%-15s dns=%s\n",
                     st->name,
                     net_state_name(st->state),
                     st->ip_cidr[0] ? st->ip_cidr : "-",
                     st->gateway[0] ? st->gateway : "-",
                     st->dns[0] ? st->dns : "-");
        if (n < 0 || pos + (size_t)n >= out_sz) {
            return -1;
        }
        pos += (size_t)n;
    }
    return (int)pos;
}

int net_parse_ctl_cmd(const char *line, char *cmd_out, size_t cmd_sz,
                      char *if_out, size_t if_sz) {
    if (!line || !cmd_out || cmd_sz == 0 || !if_out || if_sz == 0) {
        return -1;
    }
    cmd_out[0] = '\0';
    if_out[0] = '\0';

    while (*line && isspace((unsigned char)*line)) {
        line++;
    }
    if (*line == '\0') {
        return -1;
    }

    size_t c = 0;
    while (*line && !isspace((unsigned char)*line) && c + 1 < cmd_sz) {
        cmd_out[c++] = *line++;
    }
    cmd_out[c] = '\0';
    if (*line && !isspace((unsigned char)*line)) {
        return -1;
    }

    while (*line && isspace((unsigned char)*line)) {
        line++;
    }
    size_t f = 0;
    while (*line && !isspace((unsigned char)*line) && f + 1 < if_sz) {
        if_out[f++] = *line++;
    }
    if_out[f] = '\0';

    if (strcmp(cmd_out, "STATUS") == 0) {
        return 0;
    }
    if ((strcmp(cmd_out, "UP") == 0 || strcmp(cmd_out, "DOWN") == 0 ||
         strcmp(cmd_out, "RENEW") == 0) &&
        if_out[0] != '\0') {
        return 0;
    }
    return -1;
}
