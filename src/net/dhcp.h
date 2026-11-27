#ifndef WINLINUX_NET_DHCP_H
#define WINLINUX_NET_DHCP_H

#include <arpa/inet.h>
#include <stddef.h>
#include <stdint.h>

#define DHCP_SERVER_PORT 67
#define DHCP_CLIENT_PORT 68
#define DHCP_MAGIC_COOKIE 0x63825363U
#define DHCP_MAX_DNS 4

#define DHCP_MSG_DISCOVER 1
#define DHCP_MSG_OFFER    2
#define DHCP_MSG_REQUEST  3
#define DHCP_MSG_DECLINE  4
#define DHCP_MSG_ACK      5
#define DHCP_MSG_NAK      6
#define DHCP_MSG_RELEASE  7

struct dhcp_lease {
    uint8_t msg_type;
    struct in_addr yiaddr;
    struct in_addr server_id;
    struct in_addr subnet_mask;
    uint8_t prefix_len;
    struct in_addr router;
    int has_router;
    struct in_addr dns[DHCP_MAX_DNS];
    size_t dns_count;
    uint32_t lease_time;
    uint32_t t1;
    uint32_t t2;
};

/* Converts an IPv4 subnet mask to a CIDR prefix length (returns 24 if invalid/0). */
uint8_t dhcp_mask_to_prefix(struct in_addr mask);

/* Builds a DHCPDISCOVER BOOTP/DHCP payload into out. Returns length or -1 on error. */
int dhcp_build_discover(uint32_t xid, const uint8_t mac[6], const char *hostname,
                        uint8_t *out, size_t out_sz);

/* Builds a DHCPREQUEST BOOTP/DHCP payload into out.
 * Pass include_server_id != 0 when selecting an offer; 0 when renewing/rebinding. */
int dhcp_build_request(uint32_t xid, const uint8_t mac[6], struct in_addr req_ip,
                       struct in_addr server_id, struct in_addr ciaddr,
                       int include_server_id, const char *hostname,
                       uint8_t *out, size_t out_sz);

/* Parses a DHCP reply payload matching xid and mac. Returns 0 on success, -1 on error. */
int dhcp_parse_reply(const uint8_t *pkt, size_t len, uint32_t xid, const uint8_t mac[6],
                     struct dhcp_lease *out);

/* Wraps a DHCP payload in IPv4 + UDP headers (src:sport -> dst:dport). Returns total bytes. */
int dhcp_wrap_udp_ip(struct in_addr src_ip, uint16_t src_port,
                     struct in_addr dst_ip, uint16_t dst_port,
                     const uint8_t *payload, size_t payload_len,
                     uint8_t *out, size_t out_sz);

/* Validates an IPv4 + UDP packet and extracts its UDP payload pointer and length. */
int dhcp_unwrap_udp_ip(const uint8_t *pkt, size_t len, uint16_t expected_dst_port,
                       const uint8_t **payload_out, size_t *payload_len_out);

/* Atomically writes nameserver entries to path (e.g. /run/resolv.conf). */
int dhcp_write_resolv_conf(const char *path, const char *ifname,
                           const struct in_addr *dns, size_t count);

#endif
