#ifndef ZRAM_H
#define ZRAM_H

/* Computes zram swap size in bytes (~50% of MemTotal, clamped to 64..512 MiB). */
unsigned long long zram_calc_disksize(unsigned long long mem_total_kb);

/* Writes a Linux v1 SWAPSPACE2 header for size_bytes onto an open fd.
 * Returns 0 on success, -1 on invalid arguments or I/O error.
 */
int zram_write_swap_header(int fd, unsigned long long size_bytes, unsigned long page_size);

/* Configures sysfs_dir (e.g. /sys/block/zram0) and activates dev_path (/dev/zram0)
 * as compressed RAM swap. Returns 0 if activated, 1 if skipped/already active, -1 on error.
 */
int zram_setup_swap(const char *sysfs_dir, const char *dev_path);

#endif
