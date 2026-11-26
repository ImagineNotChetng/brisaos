#ifndef WINLINUX_BLKPROBE_H
#define WINLINUX_BLKPROBE_H

/* Filesystem identity read from a block device's superblock / boot sector. */
struct blk_info {
    char fstype[8];  /* "ext4" or "vfat" */
    char uuid[37];   /* ext4: 8-4-4-4-12 hex; vfat: XXXX-XXXX volume serial */
    char label[17];  /* trailing spaces trimmed; empty if none */
};

/* Identifies an ext2/3/4 or FAT12/16/32 filesystem on fd.
 * Returns 0 if one was found, -1 otherwise.
 */
int blkprobe_fd(int fd, struct blk_info *out);

/* Copies label into out with characters unsafe in a file name ('/', spaces, control
 * characters) replaced by '_'. Returns the length of out (0 if label is empty).
 */
int blkprobe_safe_name(const char *label, char *out, int out_sz);

#endif
