#define _GNU_SOURCE

#include "fwrule.h"

#include <arpa/inet.h>
#include <errno.h>
#include <inttypes.h>
#include <linux/netfilter.h>
#include <linux/netfilter/nf_tables.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int open_nfnl(void) {
    int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_NETFILTER);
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

static int send_batch(int fd, const uint8_t *buf, size_t len, uint32_t seq_start,
                      uint32_t seq_end, int ignore_enoent) {
    if (send(fd, buf, len, 0) != (ssize_t)len) {
        return -1;
    }

    /* Check all ACKs in the batch; non-blocking drain after last seq or read until end. */
    struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char rx[8192];
    int saw_err = 0;
    int err_code = 0;
    while (1) {
        ssize_t n = recv(fd, rx, sizeof(rx), 0);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            return -1;
        }
        if (n == 0) {
            break;
        }
        const struct nlmsghdr *h = (const struct nlmsghdr *)rx;
        int rlen = (int)n;
        int done = 0;
        for (; NLMSG_OK(h, rlen); h = NLMSG_NEXT(h, rlen)) {
            if (h->nlmsg_type == NLMSG_ERROR) {
                const struct nlmsgerr *err = (const struct nlmsgerr *)NLMSG_DATA(h);
                if (err->error < 0) {
                    int e = -err->error;
                    if (!(ignore_enoent && e == ENOENT)) {
                        saw_err = 1;
                        err_code = e;
                    }
                }
                if (h->nlmsg_seq >= seq_end - 2 && h->nlmsg_seq >= seq_start) {
                    done = 1;
                }
            }
        }
        if (done) {
            break;
        }
        /* Quickly check if no more queued ACKs remain. */
        struct timeval short_tv = {.tv_sec = 0, .tv_usec = 20000};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &short_tv, sizeof(short_tv));
    }

    if (saw_err) {
        errno = err_code;
        return -1;
    }
    return 0;
}

static const char *hook_name(uint32_t h) {
    switch (h) {
    case NF_INET_LOCAL_IN:
        return "input";
    case NF_INET_FORWARD:
        return "forward";
    case NF_INET_LOCAL_OUT:
        return "output";
    default:
        return "?";
    }
}

static const char *policy_name(uint32_t p) {
    return p == NF_ACCEPT ? "accept" : "drop";
}

static void parse_counter_expr(const struct nlattr *expr_data, uint64_t *pkts, uint64_t *bytes) {
    int rem = (int)(expr_data->nla_len - NLA_HDRLEN);
    const struct nlattr *a = (const struct nlattr *)((const char *)expr_data + NLA_HDRLEN);
    for (; rem >= (int)NLA_HDRLEN && a->nla_len >= NLA_HDRLEN && a->nla_len <= rem;
         rem -= NLA_ALIGN(a->nla_len), a = (const struct nlattr *)((const char *)a + NLA_ALIGN(a->nla_len))) {
        uint16_t t = a->nla_type & NLA_TYPE_MASK;
        if (t == NFTA_COUNTER_PACKETS && a->nla_len >= NLA_HDRLEN + 8) {
            uint64_t v = 0;
            memcpy(&v, (const char *)a + NLA_HDRLEN, 8);
            *pkts = __builtin_bswap64(v);
        } else if (t == NFTA_COUNTER_BYTES && a->nla_len >= NLA_HDRLEN + 8) {
            uint64_t v = 0;
            memcpy(&v, (const char *)a + NLA_HDRLEN, 8);
            *bytes = __builtin_bswap64(v);
        }
    }
}

static void print_rule_msg(const struct nlmsghdr *h) {
    if (h->nlmsg_len < NLMSG_LENGTH(sizeof(struct nfgenmsg))) {
        return;
    }
    const struct nfgenmsg *nfg = (const struct nfgenmsg *)NLMSG_DATA(h);
    const char *table = "";
    const char *chain = "";
    int has_counter = 0;
    uint64_t pkts = 0, bytes = 0;
    char desc[128] = "rule";

    int rem = (int)(h->nlmsg_len - NLMSG_ALIGN(NLMSG_LENGTH(sizeof(*nfg))));
    const struct nlattr *a = (const struct nlattr *)((const char *)nfg + NLMSG_ALIGN(sizeof(*nfg)));
    for (; rem >= (int)NLA_HDRLEN && a->nla_len >= NLA_HDRLEN && a->nla_len <= rem;
         rem -= NLA_ALIGN(a->nla_len), a = (const struct nlattr *)((const char *)a + NLA_ALIGN(a->nla_len))) {
        uint16_t t = a->nla_type & NLA_TYPE_MASK;
        if (t == NFTA_RULE_TABLE) {
            table = (const char *)a + NLA_HDRLEN;
        } else if (t == NFTA_RULE_CHAIN) {
            chain = (const char *)a + NLA_HDRLEN;
        } else if (t == NFTA_RULE_EXPRESSIONS) {
            int erem = (int)(a->nla_len - NLA_HDRLEN);
            const struct nlattr *el = (const struct nlattr *)((const char *)a + NLA_HDRLEN);
            int is_lo = 0, is_ct = 0;
            for (; erem >= (int)NLA_HDRLEN && el->nla_len >= NLA_HDRLEN && el->nla_len <= erem;
                 erem -= NLA_ALIGN(el->nla_len),
                 el = (const struct nlattr *)((const char *)el + NLA_ALIGN(el->nla_len))) {
                int xrem = (int)(el->nla_len - NLA_HDRLEN);
                const struct nlattr *xa = (const struct nlattr *)((const char *)el + NLA_HDRLEN);
                const char *ename = "";
                const struct nlattr *edata = NULL;
                for (; xrem >= (int)NLA_HDRLEN && xa->nla_len >= NLA_HDRLEN && xa->nla_len <= xrem;
                     xrem -= NLA_ALIGN(xa->nla_len),
                     xa = (const struct nlattr *)((const char *)xa + NLA_ALIGN(xa->nla_len))) {
                    uint16_t xt = xa->nla_type & NLA_TYPE_MASK;
                    if (xt == NFTA_EXPR_NAME) {
                        ename = (const char *)xa + NLA_HDRLEN;
                    } else if (xt == NFTA_EXPR_DATA) {
                        edata = xa;
                    }
                }
                if (strcmp(ename, "meta") == 0) {
                    is_lo = 1;
                } else if (strcmp(ename, "ct") == 0) {
                    is_ct = 1;
                } else if (strcmp(ename, "counter") == 0 && edata) {
                    has_counter = 1;
                    parse_counter_expr(edata, &pkts, &bytes);
                }
            }
            if (is_lo) {
                snprintf(desc, sizeof(desc), "iifname lo accept");
            } else if (is_ct) {
                snprintf(desc, sizeof(desc), "ct state established,related accept");
            } else {
                snprintf(desc, sizeof(desc), "drop");
            }
        }
    }

    if (strcmp(table, FW_TABLE_NAME) == 0) {
        if (has_counter) {
            printf("    [%s] %s (packets=%" PRIu64 " bytes=%" PRIu64 ")\n",
                   chain, desc, pkts, bytes);
        } else {
            printf("    [%s] %s\n", chain, desc);
        }
    }
}

static int cmd_status(int fd) {
    struct {
        struct nlmsghdr nh;
        struct nfgenmsg nfg;
    } req;
    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.nfg));
    req.nh.nlmsg_type = (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_GETCHAIN);
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    req.nh.nlmsg_seq = 1;
    req.nfg.nfgen_family = NFPROTO_INET;
    req.nfg.version = NFNETLINK_V0;

    if (send(fd, &req, req.nh.nlmsg_len, 0) < 0) {
        perror("fwctl: send");
        return 1;
    }

    printf("table inet %s\n", FW_TABLE_NAME);
    int chains = 0;
    char rx[8192];
    while (1) {
        ssize_t n = recv(fd, rx, sizeof(rx), 0);
        if (n <= 0) {
            break;
        }
        const struct nlmsghdr *h = (const struct nlmsghdr *)rx;
        int rlen = (int)n;
        int done = 0;
        for (; NLMSG_OK(h, rlen); h = NLMSG_NEXT(h, rlen)) {
            if (h->nlmsg_type == NLMSG_DONE) {
                done = 1;
                break;
            }
            if (h->nlmsg_type == NLMSG_ERROR) {
                done = 1;
                break;
            }
            if (NFNL_MSG_TYPE(h->nlmsg_type) != NFT_MSG_NEWCHAIN ||
                h->nlmsg_len < NLMSG_LENGTH(sizeof(struct nfgenmsg))) {
                continue;
            }
            const struct nfgenmsg *nfg = (const struct nfgenmsg *)NLMSG_DATA(h);
            const char *tbl = "", *chn = "";
            uint32_t hk = 0, pol = NF_ACCEPT;
            int has_hook = 0;
            int rem = (int)(h->nlmsg_len - NLMSG_ALIGN(NLMSG_LENGTH(sizeof(*nfg))));
            const struct nlattr *a = (const struct nlattr *)((const char *)nfg + NLMSG_ALIGN(sizeof(*nfg)));
            for (; rem >= (int)NLA_HDRLEN && a->nla_len >= NLA_HDRLEN && a->nla_len <= rem;
                 rem -= NLA_ALIGN(a->nla_len), a = (const struct nlattr *)((const char *)a + NLA_ALIGN(a->nla_len))) {
                uint16_t t = a->nla_type & NLA_TYPE_MASK;
                if (t == NFTA_CHAIN_TABLE) {
                    tbl = (const char *)a + NLA_HDRLEN;
                } else if (t == NFTA_CHAIN_NAME) {
                    chn = (const char *)a + NLA_HDRLEN;
                } else if (t == NFTA_CHAIN_POLICY && a->nla_len >= NLA_HDRLEN + 4) {
                    uint32_t v = 0;
                    memcpy(&v, (const char *)a + NLA_HDRLEN, 4);
                    pol = ntohl(v);
                } else if (t == NFTA_CHAIN_HOOK) {
                    int hrem = (int)(a->nla_len - NLA_HDRLEN);
                    const struct nlattr *ha = (const struct nlattr *)((const char *)a + NLA_HDRLEN);
                    for (; hrem >= (int)NLA_HDRLEN && ha->nla_len >= NLA_HDRLEN && ha->nla_len <= hrem;
                         hrem -= NLA_ALIGN(ha->nla_len),
                         ha = (const struct nlattr *)((const char *)ha + NLA_ALIGN(ha->nla_len))) {
                        if ((ha->nla_type & NLA_TYPE_MASK) == NFTA_HOOK_HOOKNUM &&
                            ha->nla_len >= NLA_HDRLEN + 4) {
                            uint32_t v = 0;
                            memcpy(&v, (const char *)ha + NLA_HDRLEN, 4);
                            hk = ntohl(v);
                            has_hook = 1;
                        }
                    }
                }
            }
            if (strcmp(tbl, FW_TABLE_NAME) == 0) {
                chains++;
                if (has_hook) {
                    printf("  chain %s hook=%s policy=%s\n", chn, hook_name(hk), policy_name(pol));
                } else {
                    printf("  chain %s policy=%s\n", chn, policy_name(pol));
                }
            }
        }
        if (done) {
            break;
        }
    }

    if (chains == 0) {
        printf("  (inactive)\n");
        return 0;
    }

    memset(&req, 0, sizeof(req));
    req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.nfg));
    req.nh.nlmsg_type = (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_GETRULE);
    req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    req.nh.nlmsg_seq = 2;
    req.nfg.nfgen_family = NFPROTO_INET;
    req.nfg.version = NFNETLINK_V0;

    if (send(fd, &req, req.nh.nlmsg_len, 0) < 0) {
        perror("fwctl: send");
        return 1;
    }

    while (1) {
        ssize_t n = recv(fd, rx, sizeof(rx), 0);
        if (n <= 0) {
            break;
        }
        const struct nlmsghdr *h = (const struct nlmsghdr *)rx;
        int rlen = (int)n;
        int done = 0;
        for (; NLMSG_OK(h, rlen); h = NLMSG_NEXT(h, rlen)) {
            if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR) {
                done = 1;
                break;
            }
            if (NFNL_MSG_TYPE(h->nlmsg_type) == NFT_MSG_NEWRULE) {
                print_rule_msg(h);
            }
        }
        if (done) {
            break;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    const char *cmd = argc >= 2 ? argv[1] : "status";
    if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
        fprintf(stderr, "Usage: fwctl [apply | flush | status]\n");
        return 0;
    }

    int fd = open_nfnl();
    if (fd < 0) {
        perror("fwctl: netlink");
        return 1;
    }

    uint8_t batch[FW_BATCH_BUF_SIZE];
    uint32_t seq = 1;
    int rc = 1;

    if (strcmp(cmd, "apply") == 0) {
        uint32_t d_start = seq;
        int dlen = fw_build_delete_batch(batch, sizeof(batch), &seq);
        if (dlen > 0) {
            send_batch(fd, batch, (size_t)dlen, d_start, seq, 1);
        }
        uint32_t a_start = seq;
        int alen = fw_build_default_batch(batch, sizeof(batch), &seq);
        if (alen < 0 || send_batch(fd, batch, (size_t)alen, a_start, seq, 0) < 0) {
            fprintf(stderr, "[ERR] fwctl: failed to apply nftables rules: %s\n", strerror(errno));
            rc = 1;
        } else {
            printf("[OK] fwctl: Applied default firewall (inet filter: input=drop, output=accept)\n");
            rc = 0;
        }
    } else if (strcmp(cmd, "flush") == 0) {
        uint32_t d_start = seq;
        int dlen = fw_build_delete_batch(batch, sizeof(batch), &seq);
        if (dlen < 0 || send_batch(fd, batch, (size_t)dlen, d_start, seq, 1) < 0) {
            fprintf(stderr, "[ERR] fwctl: flush failed: %s\n", strerror(errno));
            rc = 1;
        } else {
            printf("[OK] fwctl: Flushed inet filter table\n");
            rc = 0;
        }
    } else if (strcmp(cmd, "status") == 0) {
        rc = cmd_status(fd);
    } else {
        fprintf(stderr, "Usage: fwctl [apply | flush | status]\n");
        rc = 1;
    }

    close(fd);
    return rc;
}
