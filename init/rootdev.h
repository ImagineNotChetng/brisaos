#ifndef ROOTDEV_H
#define ROOTDEV_H

#include <stddef.h>

/* Extracts the root=<spec> value from a kernel cmdline string.
 * Returns 1 if found, 0 if absent, -1 if truncated/invalid.
 */
int cmdline_get_root(const char *cmdline, char *out, size_t out_sz);

/* Returns 1 if whitespace-delimited flag exists in cmdline, 0 otherwise. */
int cmdline_has_flag(const char *cmdline, const char *flag);

enum fsck_result {
    FSCK_OK = 0,
    FSCK_REPAIRED = 1,
    FSCK_FAILED = 2
};

/* Maps waitpid() exit status from e2fsck -p to an fsck_result. */
enum fsck_result fsck_interpret_status(int wait_status);

/* Reads ext4 superblock UUID and volume label from an open block/image fd.
 * Returns 0 on valid ext4 superblock, -1 otherwise.
 */
int ext4_read_super_ids(int fd, char uuid_out[37], char label_out[17]);

/* Resolves root_spec (/dev/..., LABEL=..., or UUID=...) to a /dev/<node> path,
 * polling /sys/class/block up to timeout_ms milliseconds.
 * Returns 0 on success, -1 on failure.
 */
int resolve_root_device(const char *root_spec, char *dev_path_out, size_t out_sz,
                        int timeout_ms);

#endif
