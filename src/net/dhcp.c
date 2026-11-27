#include "dhcp.h"

#include <stdio.h>
#include <string.h>

#define BOOTP_OP_REQUEST 1
#define BOOTP_OP_REPLY   2
#define BOOTP_HTYPE_ETH  1
#define BOOTP_HLEN_ETH   6
#define BOOTP_FIXED_LEN  236

#define OPT_PAD          0
#define OPT_SUBNET_MASK  1
#define OPT_ROUTER       3
#define OPT_DNS          6
#define OPT_HOSTNAME     12
#define OPT_REQ_IP       50
#define OPT_LEASE_TIME   51
#define OPT_MSG_TYPE     53
#define OPT_SERVER_ID    54
#define OPT_PARAM_LIST   55
#define OPT_T1           58
#define OPT_T2           59
#define OPT_END          255

#define IPV4_HDR_LEN     20
#define UDP_HDR_LEN      8

/* Computes Internet checksum (RFC 1071) over data, optionally seeded with an initial sum. */
static uint16_t inet_checksum_sum(uint32_t sum, const uint8_t *data, size_t len) {
    size_t i = 0;
    while (i + 1 < len) {
        sum += ((uint32_t)data[i] << 8) | (uint32_t)data[i + 1];
        i += 2;
    }
    if (i < len) {
        sum += (uint32_t)data[i] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xffffU) + (sum >> 16);
    }
    return (uint16_t)(~sum);
}

uint8_t dhcp_mask_to_prefix(struct in_addr mask) {
    uint32_t m = ntohl(mask.s_addr);
    if (m == 0) {
        return 24;
    }
    uint8_t pfx = 0;
    uint32_t bit = 0x80000000U;
    while (bit != 0 && (m & bit) != 0) {
        pfx++;
        bit >>= 1;
    }
    if (bit != 0 && (m & (bit - 1)) != 0) {
        return 24; /* non-contiguous mask fallback */
    }
    return pfx;
}

/* Writes the fixed 236-byte BOOTP header and 4-byte DHCP magic cookie. */
static int write_bootp_header(uint32_t xid, const uint8_t mac[6], struct in_addr ciaddr,
                              uint16_t flags, uint8_t *out, size_t out_sz) {
    if (out_sz < BOOTP_FIXED_LEN + 4) {
        return -1;
    }
    memset(out, 0, BOOTP_FIXED_LEN + 4);
    out[0] = BOOTP_OP_REQUEST;
    out[1] = BOOTP_HTYPE_ETH;
    out[2] = BOOTP_HLEN_ETH;
    uint32_t net_xid = htonl(xid);
    memcpy(out + 4, &net_xid, 4);
    uint16_t net_flags = htons(flags);
    memcpy(out + 10, &net_flags, 2);
    memcpy(out + 12, &ciaddr.s_addr, 4);
    memcpy(out + 28, mac, 6);

    uint32_t cookie = htonl(DHCP_MAGIC_COOKIE);
    memcpy(out + BOOTP_FIXED_LEN, &cookie, 4);
    return BOOTP_FIXED_LEN + 4;
}

/* Appends one TLV option to the DHCP option buffer. */
static int add_opt(uint8_t *buf, size_t pos, size_t max_sz, uint8_t code,
                   const void *val, uint8_t len) {
    if (pos + 2U + len + 1U > max_sz) {
        return -1;
    }
    buf[pos++] = code;
    buf[pos++] = len;
    if (len > 0 && val != NULL) {
        memcpy(buf + pos, val, len);
        pos += len;
    }
    return (int)pos;
}

/* Appends the standard hostname (if set), parameter request list, and END option. */
static int finish_options(uint8_t *out, int pos, size_t out_sz, const char *hostname) {
    if (pos < 0) {
        return -1;
    }
    if (hostname && hostname[0] != '\0') {
        size_t hlen = strlen(hostname);
        if (hlen > 63) {
            hlen = 63;
        }
        pos = add_opt(out, (size_t)pos, out_sz, OPT_HOSTNAME, hostname, (uint8_t)hlen);
        if (pos < 0) {
            return -1;
        }
    }

    static const uint8_t params[] = {OPT_SUBNET_MASK, OPT_ROUTER, OPT_DNS, OPT_LEASE_TIME,
                                     OPT_T1, OPT_T2};
    pos = add_opt(out, (size_t)pos, out_sz, OPT_PARAM_LIST, params, (uint8_t)sizeof(params));
    if (pos < 0 || (size_t)pos >= out_sz) {
        return -1;
    }
    out[pos++] = OPT_END;

    /* Pad to BOOTP minimum 300 bytes when space allows for strict servers/relays. */
    while (pos < 300 && (size_t)pos < out_sz) {
        out[pos++] = OPT_PAD;
    }
    return pos;
}

int dhcp_build_discover(uint32_t xid, const uint8_t mac[6], const char *hostname,
                        uint8_t *out, size_t out_sz) {
    if (!mac || !out) {
        return -1;
    }
    struct in_addr zero = {0};
    int pos = write_bootp_header(xid, mac, zero, 0x8000U, out, out_sz);
    if (pos < 0) {
        return -1;
    }
    uint8_t mtype = DHCP_MSG_DISCOVER;
    pos = add_opt(out, (size_t)pos, out_sz, OPT_MSG_TYPE, &mtype, 1);
    return finish_options(out, pos, out_sz, hostname);
}

int dhcp_build_request(uint32_t xid, const uint8_t mac[6], struct in_addr req_ip,
                       struct in_addr server_id, struct in_addr ciaddr,
                       int include_server_id, const char *hostname,
                       uint8_t *out, size_t out_sz) {
    if (!mac || !out) {
        return -1;
    }
    uint16_t flags = ciaddr.s_addr == 0 ? 0x8000U : 0x0000U;
    int pos = write_bootp_header(xid, mac, ciaddr, flags, out, out_sz);
    if (pos < 0) {
        return -1;
    }
    uint8_t mtype = DHCP_MSG_REQUEST;
    pos = add_opt(out, (size_t)pos, out_sz, OPT_MSG_TYPE, &mtype, 1);
    if (pos < 0) {
        return -1;
    }
    if (ciaddr.s_addr == 0 && req_ip.s_addr != 0) {
        pos = add_opt(out, (size_t)pos, out_sz, OPT_REQ_IP, &req_ip.s_addr, 4);
        if (pos < 0) {
            return -1;
        }
    }
    if (include_server_id && server_id.s_addr != 0) {
        pos = add_opt(out, (size_t)pos, out_sz, OPT_SERVER_ID, &server_id.s_addr, 4);
        if (pos < 0) {
            return -1;
        }
    }
    return finish_options(out, pos, out_sz, hostname);
}

int dhcp_parse_reply(const uint8_t *pkt, size_t len, uint32_t xid, const uint8_t mac[6],
                     struct dhcp_lease *out) {
    if (!pkt || !mac || !out || len < BOOTP_FIXED_LEN + 4) {
        return -1;
    }
    if (pkt[0] != BOOTP_OP_REPLY || pkt[1] != BOOTP_HTYPE_ETH || pkt[2] != BOOTP_HLEN_ETH) {
        return -1;
    }

    uint32_t pkt_xid = 0;
    memcpy(&pkt_xid, pkt + 4, 4);
    if (ntohl(pkt_xid) != xid) {
        return -1;
    }
    if (memcmp(pkt + 28, mac, 6) != 0) {
        return -1;
    }

    uint32_t cookie = 0;
    memcpy(&cookie, pkt + BOOTP_FIXED_LEN, 4);
    if (ntohl(cookie) != DHCP_MAGIC_COOKIE) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    memcpy(&out->yiaddr.s_addr, pkt + 16, 4);

    size_t pos = BOOTP_FIXED_LEN + 4;
    while (pos < len) {
        uint8_t code = pkt[pos++];
        if (code == OPT_PAD) {
            continue;
        }
        if (code == OPT_END) {
            break;
        }
        if (pos >= len) {
            return -1;
        }
        uint8_t olen = pkt[pos++];
        if (pos + olen > len) {
            return -1;
        }
        const uint8_t *val = pkt + pos;
        pos += olen;

        switch (code) {
        case OPT_MSG_TYPE:
            if (olen >= 1) {
                out->msg_type = val[0];
            }
            break;
        case OPT_SUBNET_MASK:
            if (olen >= 4) {
                memcpy(&out->subnet_mask.s_addr, val, 4);
                out->prefix_len = dhcp_mask_to_prefix(out->subnet_mask);
            }
            break;
        case OPT_ROUTER:
            if (olen >= 4) {
                memcpy(&out->router.s_addr, val, 4);
                out->has_router = 1;
            }
            break;
        case OPT_DNS:
            for (size_t off = 0; off + 4 <= olen && out->dns_count < DHCP_MAX_DNS; off += 4) {
                memcpy(&out->dns[out->dns_count].s_addr, val + off, 4);
                out->dns_count++;
            }
            break;
        case OPT_LEASE_TIME:
            if (olen >= 4) {
                uint32_t v = 0;
                memcpy(&v, val, 4);
                out->lease_time = ntohl(v);
            }
            break;
        case OPT_SERVER_ID:
            if (olen >= 4) {
                memcpy(&out->server_id.s_addr, val, 4);
            }
            break;
        case OPT_T1:
            if (olen >= 4) {
                uint32_t v = 0;
                memcpy(&v, val, 4);
                out->t1 = ntohl(v);
            }
            break;
        case OPT_T2:
            if (olen >= 4) {
                uint32_t v = 0;
                memcpy(&v, val, 4);
                out->t2 = ntohl(v);
            }
            break;
        default:
            break;
        }
    }

    if (out->msg_type == 0) {
        return -1;
    }
    if (out->prefix_len == 0) {
        out->prefix_len = dhcp_mask_to_prefix(out->subnet_mask);
    }
    if (out->lease_time == 0) {
        out->lease_time = 3600;
    }
    if (out->t1 == 0) {
        out->t1 = out->lease_time / 2;
    }
    if (out->t2 == 0) {
        out->t2 = (out->lease_time * 7) / 8;
    }
    return 0;
}

int dhcp_wrap_udp_ip(struct in_addr src_ip, uint16_t src_port,
                     struct in_addr dst_ip, uint16_t dst_port,
                     const uint8_t *payload, size_t payload_len,
                     uint8_t *out, size_t out_sz) {
    size_t udp_len = UDP_HDR_LEN + payload_len;
    size_t total_len = IPV4_HDR_LEN + udp_len;
    if (!payload || !out || total_len > out_sz || total_len > 65535U) {
        return -1;
    }

    memset(out, 0, IPV4_HDR_LEN + UDP_HDR_LEN);
    out[0] = 0x45; /* IPv4, IHL=5 */
    out[1] = 0x00;
    uint16_t net_total = htons((uint16_t)total_len);
    memcpy(out + 2, &net_total, 2);
    out[8] = 64; /* TTL */
    out[9] = IPPROTO_UDP;
    memcpy(out + 12, &src_ip.s_addr, 4);
    memcpy(out + 16, &dst_ip.s_addr, 4);
    uint16_t ip_csum = htons(inet_checksum_sum(0, out, IPV4_HDR_LEN));
    memcpy(out + 10, &ip_csum, 2);

    uint8_t *udp = out + IPV4_HDR_LEN;
    uint16_t sp = htons(src_port);
    uint16_t dp = htons(dst_port);
    uint16_t ul = htons((uint16_t)udp_len);
    memcpy(udp + 0, &sp, 2);
    memcpy(udp + 2, &dp, 2);
    memcpy(udp + 4, &ul, 2);
    memcpy(udp + UDP_HDR_LEN, payload, payload_len);

    uint32_t pseudo = 0;
    for (int i = 12; i < 20; i += 2) {
        pseudo += ((uint32_t)out[i] << 8) | (uint32_t)out[i + 1];
    }
    pseudo += IPPROTO_UDP;
    pseudo += (uint32_t)udp_len;
    uint16_t udp_csum = inet_checksum_sum(pseudo, udp, udp_len);
    if (udp_csum == 0) {
        udp_csum = 0xffffU;
    }
    uint16_t net_udp_csum = htons(udp_csum);
    memcpy(udp + 6, &net_udp_csum, 2);
    return (int)total_len;
}

int dhcp_unwrap_udp_ip(const uint8_t *pkt, size_t len, uint16_t expected_dst_port,
                       const uint8_t **payload_out, size_t *payload_len_out) {
    if (!pkt || !payload_out || !payload_len_out || len < IPV4_HDR_LEN + UDP_HDR_LEN) {
        return -1;
    }
    if ((pkt[0] >> 4) != 4) {
        return -1;
    }
    size_t ihl = (size_t)(pkt[0] & 0x0fU) * 4U;
    if (ihl < IPV4_HDR_LEN || len < ihl + UDP_HDR_LEN || pkt[9] != IPPROTO_UDP) {
        return -1;
    }
    uint16_t net_total = 0;
    memcpy(&net_total, pkt + 2, 2);
    size_t ip_total = ntohs(net_total);
    if (ip_total < ihl + UDP_HDR_LEN || ip_total > len) {
        return -1;
    }

    const uint8_t *udp = pkt + ihl;
    uint16_t net_dp = 0, net_ulen = 0;
    memcpy(&net_dp, udp + 2, 2);
    memcpy(&net_ulen, udp + 4, 2);
    size_t ulen = ntohs(net_ulen);
    if (ntohs(net_dp) != expected_dst_port || ulen < UDP_HDR_LEN || ihl + ulen > ip_total) {
        return -1;
    }

    *payload_out = udp + UDP_HDR_LEN;
    *payload_len_out = ulen - UDP_HDR_LEN;
    return 0;
}

int dhcp_write_resolv_conf(const char *path, const char *ifname,
                           const struct in_addr *dns, size_t count) {
    if (!path || !dns || count == 0) {
        return -1;
    }

    char tmp[256];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) {
        return -1;
    }

    FILE *f = fopen(tmp, "w");
    if (!f) {
        return -1;
    }
    fprintf(f, "# Generated by dhcpc%s%s\n", ifname ? " for " : "", ifname ? ifname : "");
    size_t written = 0;
    for (size_t i = 0; i < count && written < 3; i++) {
        char ip[INET_ADDRSTRLEN];
        if (dns[i].s_addr != 0 && inet_ntop(AF_INET, &dns[i], ip, sizeof(ip))) {
            fprintf(f, "nameserver %s\n", ip);
            written++;
        }
    }
    if (fclose(f) != 0 || written == 0) {
        remove(tmp);
        return -1;
    }
    if (rename(tmp, path) != 0) {
        remove(tmp);
        return -1;
    }
    return 0;
}
