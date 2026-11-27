#ifndef WINLINUX_NET_FWRULE_H
#define WINLINUX_NET_FWRULE_H

#include <stddef.h>
#include <stdint.h>

#define FW_TABLE_NAME "filter"
#define FW_BATCH_BUF_SIZE 8192

/* Builds an nf_tables netlink batch creating inet table "filter" with default rules:
 *   input (policy drop): iifname "lo" accept; ct state established,related accept; counter drop
 *   forward (policy drop)
 *   output (policy accept)
 * Returns total byte length written into buf, or -1 on error. */
int fw_build_default_batch(uint8_t *buf, size_t buf_sz, uint32_t *seq_io);

/* Builds an nf_tables netlink batch deleting inet table "filter". Returns byte length or -1. */
int fw_build_delete_batch(uint8_t *buf, size_t buf_sz, uint32_t *seq_io);

#endif
