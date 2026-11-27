#define _GNU_SOURCE

#include "fwrule.h"

#include <arpa/inet.h>
#include <linux/if.h>
#include <linux/netfilter.h>
#include <linux/netfilter/nf_conntrack_common.h>
#include <linux/netfilter/nf_tables.h>
#include <linux/netfilter/nfnetlink.h>
#include <linux/netlink.h>
#include <string.h>

struct nl_writer {
    uint8_t *buf;
    size_t cap;
    size_t pos;
    int overflow;
};

static struct nlmsghdr *begin_nlmsg(struct nl_writer *w, uint16_t type, uint16_t flags,
                                    uint8_t family, uint16_t res_id, uint32_t *seq) {
    size_t hdr_len = NLMSG_LENGTH(sizeof(struct nfgenmsg));
    if (w->overflow || w->pos + NLMSG_ALIGN(hdr_len) > w->cap) {
        w->overflow = 1;
        return NULL;
    }
    struct nlmsghdr *nlh = (struct nlmsghdr *)(w->buf + w->pos);
    memset(nlh, 0, NLMSG_ALIGN(hdr_len));
    nlh->nlmsg_len = (uint32_t)hdr_len;
    nlh->nlmsg_type = type;
    nlh->nlmsg_flags = flags;
    nlh->nlmsg_seq = (*seq)++;
    nlh->nlmsg_pid = 0;

    struct nfgenmsg *nfg = (struct nfgenmsg *)NLMSG_DATA(nlh);
    nfg->nfgen_family = family;
    nfg->version = NFNETLINK_V0;
    nfg->res_id = res_id;

    w->pos += NLMSG_ALIGN(hdr_len);
    return nlh;
}

static void end_nlmsg(struct nl_writer *w, struct nlmsghdr *nlh) {
    if (!nlh || w->overflow) {
        return;
    }
    nlh->nlmsg_len = (uint32_t)((w->buf + w->pos) - (uint8_t *)nlh);
}

static void put_attr(struct nl_writer *w, uint16_t type, const void *data, size_t len) {
    size_t total = NLA_ALIGN(NLA_HDRLEN + len);
    if (w->overflow || w->pos + total > w->cap) {
        w->overflow = 1;
        return;
    }
    struct nlattr *nla = (struct nlattr *)(w->buf + w->pos);
    memset(nla, 0, total);
    nla->nla_len = (uint16_t)(NLA_HDRLEN + len);
    nla->nla_type = type;
    if (len > 0 && data != NULL) {
        memcpy((uint8_t *)nla + NLA_HDRLEN, data, len);
    }
    w->pos += total;
}

static void put_attr_str(struct nl_writer *w, uint16_t type, const char *s) {
    put_attr(w, type, s, strlen(s) + 1);
}

static void put_attr_u32(struct nl_writer *w, uint16_t type, uint32_t host_val) {
    uint32_t be = htonl(host_val);
    put_attr(w, type, &be, sizeof(be));
}

static void put_attr_u64(struct nl_writer *w, uint16_t type, uint64_t val) {
    put_attr(w, type, &val, sizeof(val));
}

static struct nlattr *nest_begin(struct nl_writer *w, uint16_t type) {
    if (w->overflow || w->pos + NLA_HDRLEN > w->cap) {
        w->overflow = 1;
        return NULL;
    }
    struct nlattr *nla = (struct nlattr *)(w->buf + w->pos);
    nla->nla_type = (uint16_t)(type | NLA_F_NESTED);
    nla->nla_len = NLA_HDRLEN;
    w->pos += NLA_HDRLEN;
    return nla;
}

static void nest_end(struct nl_writer *w, struct nlattr *nla) {
    if (!nla || w->overflow) {
        return;
    }
    nla->nla_len = (uint16_t)((w->buf + w->pos) - (uint8_t *)nla);
}

static void add_counter_expr(struct nl_writer *w) {
    struct nlattr *elem = nest_begin(w, NFTA_LIST_ELEM);
    put_attr_str(w, NFTA_EXPR_NAME, "counter");
    struct nlattr *data = nest_begin(w, NFTA_EXPR_DATA);
    put_attr_u64(w, NFTA_COUNTER_PACKETS, 0);
    put_attr_u64(w, NFTA_COUNTER_BYTES, 0);
    nest_end(w, data);
    nest_end(w, elem);
}

static void add_verdict_expr(struct nl_writer *w, uint32_t verdict) {
    struct nlattr *elem = nest_begin(w, NFTA_LIST_ELEM);
    put_attr_str(w, NFTA_EXPR_NAME, "immediate");
    struct nlattr *data = nest_begin(w, NFTA_EXPR_DATA);
    put_attr_u32(w, NFTA_IMMEDIATE_DREG, NFT_REG_VERDICT);
    struct nlattr *imm = nest_begin(w, NFTA_IMMEDIATE_DATA);
    struct nlattr *vd = nest_begin(w, NFTA_DATA_VERDICT);
    put_attr_u32(w, NFTA_VERDICT_CODE, verdict);
    nest_end(w, vd);
    nest_end(w, imm);
    nest_end(w, data);
    nest_end(w, elem);
}

static void add_chain(struct nl_writer *w, const char *name, uint32_t hook,
                      uint32_t policy, uint32_t *seq) {
    struct nlmsghdr *nlh = begin_nlmsg(
        w, (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_NEWCHAIN),
        NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE, NFPROTO_INET, 0, seq);
    put_attr_str(w, NFTA_CHAIN_TABLE, FW_TABLE_NAME);
    put_attr_str(w, NFTA_CHAIN_NAME, name);
    put_attr_str(w, NFTA_CHAIN_TYPE, "filter");
    put_attr_u32(w, NFTA_CHAIN_POLICY, policy);

    struct nlattr *hk = nest_begin(w, NFTA_CHAIN_HOOK);
    put_attr_u32(w, NFTA_HOOK_HOOKNUM, hook);
    put_attr_u32(w, NFTA_HOOK_PRIORITY, 0);
    nest_end(w, hk);

    struct nlattr *cnt = nest_begin(w, NFTA_CHAIN_COUNTERS);
    put_attr_u64(w, NFTA_COUNTER_PACKETS, 0);
    put_attr_u64(w, NFTA_COUNTER_BYTES, 0);
    nest_end(w, cnt);

    end_nlmsg(w, nlh);
}

/* Rule 1: iifname "lo" counter accept */
static void add_rule_lo_accept(struct nl_writer *w, uint32_t *seq) {
    struct nlmsghdr *nlh = begin_nlmsg(
        w, (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_NEWRULE),
        NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_APPEND, NFPROTO_INET, 0, seq);
    put_attr_str(w, NFTA_RULE_TABLE, FW_TABLE_NAME);
    put_attr_str(w, NFTA_RULE_CHAIN, "input");

    struct nlattr *exprs = nest_begin(w, NFTA_RULE_EXPRESSIONS);

    struct nlattr *e1 = nest_begin(w, NFTA_LIST_ELEM);
    put_attr_str(w, NFTA_EXPR_NAME, "meta");
    struct nlattr *d1 = nest_begin(w, NFTA_EXPR_DATA);
    put_attr_u32(w, NFTA_META_KEY, NFT_META_IIFNAME);
    put_attr_u32(w, NFTA_META_DREG, NFT_REG_1);
    nest_end(w, d1);
    nest_end(w, e1);

    char ifname[IFNAMSIZ];
    memset(ifname, 0, sizeof(ifname));
    memcpy(ifname, "lo", 2);

    struct nlattr *e2 = nest_begin(w, NFTA_LIST_ELEM);
    put_attr_str(w, NFTA_EXPR_NAME, "cmp");
    struct nlattr *d2 = nest_begin(w, NFTA_EXPR_DATA);
    put_attr_u32(w, NFTA_CMP_SREG, NFT_REG_1);
    put_attr_u32(w, NFTA_CMP_OP, NFT_CMP_EQ);
    struct nlattr *cdata = nest_begin(w, NFTA_CMP_DATA);
    put_attr(w, NFTA_DATA_VALUE, ifname, sizeof(ifname));
    nest_end(w, cdata);
    nest_end(w, d2);
    nest_end(w, e2);

    add_counter_expr(w);
    add_verdict_expr(w, NF_ACCEPT);

    nest_end(w, exprs);
    end_nlmsg(w, nlh);
}

/* Rule 2: ct state established,related counter accept */
static void add_rule_ct_accept(struct nl_writer *w, uint32_t *seq) {
    struct nlmsghdr *nlh = begin_nlmsg(
        w, (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_NEWRULE),
        NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_APPEND, NFPROTO_INET, 0, seq);
    put_attr_str(w, NFTA_RULE_TABLE, FW_TABLE_NAME);
    put_attr_str(w, NFTA_RULE_CHAIN, "input");

    struct nlattr *exprs = nest_begin(w, NFTA_RULE_EXPRESSIONS);

    struct nlattr *e1 = nest_begin(w, NFTA_LIST_ELEM);
    put_attr_str(w, NFTA_EXPR_NAME, "ct");
    struct nlattr *d1 = nest_begin(w, NFTA_EXPR_DATA);
    put_attr_u32(w, NFTA_CT_KEY, NFT_CT_STATE);
    put_attr_u32(w, NFTA_CT_DREG, NFT_REG32_00);
    nest_end(w, d1);
    nest_end(w, e1);

    uint32_t mask = NF_CT_STATE_BIT(IP_CT_ESTABLISHED) | NF_CT_STATE_BIT(IP_CT_RELATED);
    uint32_t zero = 0;

    struct nlattr *e2 = nest_begin(w, NFTA_LIST_ELEM);
    put_attr_str(w, NFTA_EXPR_NAME, "bitwise");
    struct nlattr *d2 = nest_begin(w, NFTA_EXPR_DATA);
    put_attr_u32(w, NFTA_BITWISE_SREG, NFT_REG32_00);
    put_attr_u32(w, NFTA_BITWISE_DREG, NFT_REG32_00);
    put_attr_u32(w, NFTA_BITWISE_LEN, sizeof(uint32_t));
    put_attr_u32(w, NFTA_BITWISE_OP, NFT_BITWISE_MASK_XOR);
    struct nlattr *m_nest = nest_begin(w, NFTA_BITWISE_MASK);
    put_attr(w, NFTA_DATA_VALUE, &mask, sizeof(mask));
    nest_end(w, m_nest);
    struct nlattr *x_nest = nest_begin(w, NFTA_BITWISE_XOR);
    put_attr(w, NFTA_DATA_VALUE, &zero, sizeof(zero));
    nest_end(w, x_nest);
    nest_end(w, d2);
    nest_end(w, e2);

    struct nlattr *e3 = nest_begin(w, NFTA_LIST_ELEM);
    put_attr_str(w, NFTA_EXPR_NAME, "cmp");
    struct nlattr *d3 = nest_begin(w, NFTA_EXPR_DATA);
    put_attr_u32(w, NFTA_CMP_SREG, NFT_REG32_00);
    put_attr_u32(w, NFTA_CMP_OP, NFT_CMP_NEQ);
    struct nlattr *cdata = nest_begin(w, NFTA_CMP_DATA);
    put_attr(w, NFTA_DATA_VALUE, &zero, sizeof(zero));
    nest_end(w, cdata);
    nest_end(w, d3);
    nest_end(w, e3);

    add_counter_expr(w);
    add_verdict_expr(w, NF_ACCEPT);

    nest_end(w, exprs);
    end_nlmsg(w, nlh);
}

/* Rule 3: counter drop (counts unsolicited incoming packets before chain policy). */
static void add_rule_counter_drop(struct nl_writer *w, uint32_t *seq) {
    struct nlmsghdr *nlh = begin_nlmsg(
        w, (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_NEWRULE),
        NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE | NLM_F_APPEND, NFPROTO_INET, 0, seq);
    put_attr_str(w, NFTA_RULE_TABLE, FW_TABLE_NAME);
    put_attr_str(w, NFTA_RULE_CHAIN, "input");

    struct nlattr *exprs = nest_begin(w, NFTA_RULE_EXPRESSIONS);
    add_counter_expr(w);
    add_verdict_expr(w, NF_DROP);
    nest_end(w, exprs);
    end_nlmsg(w, nlh);
}

int fw_build_default_batch(uint8_t *buf, size_t buf_sz, uint32_t *seq_io) {
    if (!buf || buf_sz == 0 || !seq_io) {
        return -1;
    }
    struct nl_writer w = {buf, buf_sz, 0, 0};

    struct nlmsghdr *bb = begin_nlmsg(&w, NFNL_MSG_BATCH_BEGIN, NLM_F_REQUEST,
                                      NFPROTO_UNSPEC, htons(NFNL_SUBSYS_NFTABLES), seq_io);
    end_nlmsg(&w, bb);

    struct nlmsghdr *tbl = begin_nlmsg(
        &w, (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_NEWTABLE),
        NLM_F_REQUEST | NLM_F_ACK | NLM_F_CREATE, NFPROTO_INET, 0, seq_io);
    put_attr_str(&w, NFTA_TABLE_NAME, FW_TABLE_NAME);
    end_nlmsg(&w, tbl);

    add_chain(&w, "input", NF_INET_LOCAL_IN, NF_DROP, seq_io);
    add_chain(&w, "forward", NF_INET_FORWARD, NF_DROP, seq_io);
    add_chain(&w, "output", NF_INET_LOCAL_OUT, NF_ACCEPT, seq_io);

    add_rule_lo_accept(&w, seq_io);
    add_rule_ct_accept(&w, seq_io);
    add_rule_counter_drop(&w, seq_io);

    struct nlmsghdr *be = begin_nlmsg(&w, NFNL_MSG_BATCH_END, NLM_F_REQUEST,
                                      NFPROTO_UNSPEC, htons(NFNL_SUBSYS_NFTABLES), seq_io);
    end_nlmsg(&w, be);

    return w.overflow ? -1 : (int)w.pos;
}

int fw_build_delete_batch(uint8_t *buf, size_t buf_sz, uint32_t *seq_io) {
    if (!buf || buf_sz == 0 || !seq_io) {
        return -1;
    }
    struct nl_writer w = {buf, buf_sz, 0, 0};

    struct nlmsghdr *bb = begin_nlmsg(&w, NFNL_MSG_BATCH_BEGIN, NLM_F_REQUEST,
                                      NFPROTO_UNSPEC, htons(NFNL_SUBSYS_NFTABLES), seq_io);
    end_nlmsg(&w, bb);

    struct nlmsghdr *tbl = begin_nlmsg(
        &w, (uint16_t)((NFNL_SUBSYS_NFTABLES << 8) | NFT_MSG_DELTABLE),
        NLM_F_REQUEST | NLM_F_ACK, NFPROTO_INET, 0, seq_io);
    put_attr_str(&w, NFTA_TABLE_NAME, FW_TABLE_NAME);
    end_nlmsg(&w, tbl);

    struct nlmsghdr *be = begin_nlmsg(&w, NFNL_MSG_BATCH_END, NLM_F_REQUEST,
                                      NFPROTO_UNSPEC, htons(NFNL_SUBSYS_NFTABLES), seq_io);
    end_nlmsg(&w, be);

    return w.overflow ? -1 : (int)w.pos;
}
