#define _GNU_SOURCE

#include "zram.h"

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/swap.h>
#include <unistd.h>

#define ZRAM_MIN_BYTES (64ULL * 1024ULL * 1024ULL)
#define ZRAM_MAX_BYTES (512ULL * 1024ULL * 1024ULL)
#define ZRAM_DEFAULT_BYTES (128ULL * 1024ULL * 1024ULL)

unsigned long long zram_calc_disksize(unsigned long long mem_total_kb) {
    if (mem_total_kb == 0) {
        return ZRAM_DEFAULT_BYTES;
    }
    unsigned long long bytes = (mem_total_kb * 1024ULL) / 2ULL;
    if (bytes < ZRAM_MIN_BYTES) {
        bytes = ZRAM_MIN_BYTES;
    } else if (bytes > ZRAM_MAX_BYTES) {
        bytes = ZRAM_MAX_BYTES;
    }
    return bytes & ~4095ULL;
}

int zram_write_swap_header(int fd, unsigned long long size_bytes, unsigned long page_size) {
    if (fd < 0 || page_size < 4096 || size_bytes < (unsigned long long)page_size * 10ULL) {
        return -1;
    }

    unsigned long long num_pages = size_bytes / (unsigned long long)page_size;
    if (num_pages < 10ULL || num_pages - 1ULL > 0xFFFFFFFFULL) {
        return -1;
    }

    unsigned char *page = calloc(1, page_size);
    if (!page) {
        return -1;
    }

    uint32_t version = 1;
    uint32_t last_page = (uint32_t)(num_pages - 1ULL);
    uint32_t nr_badpages = 0;

    memcpy(page + 1024, &version, sizeof(version));
    memcpy(page + 1028, &last_page, sizeof(last_page));
    memcpy(page + 1032, &nr_badpages, sizeof(nr_badpages));
    /* Deterministic non-zero UUID for zram0 swap header. */
    static const unsigned char uuid[16] = {
        0x57, 0x49, 0x4e, 0x4c, 0x5a, 0x52, 0x41, 0x4d,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01
    };
    memcpy(page + 1036, uuid, sizeof(uuid));
    memcpy(page + 1052, "zram0", 5);
    memcpy(page + page_size - 10, "SWAPSPACE2", 10);

    if (lseek(fd, 0, SEEK_SET) < 0) {
        free(page);
        return -1;
    }

    size_t written = 0;
    while (written < page_size) {
        ssize_t n = write(fd, page + written, page_size - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(page);
            return -1;
        }
        written += (size_t)n;
    }

    free(page);
    return fsync(fd) == 0 ? 0 : -1;
}

static unsigned long long read_memtotal_kb(void) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) {
        return 0;
    }
    char line[128];
    unsigned long long kb = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "MemTotal: %llu kB", &kb) == 1) {
            break;
        }
    }
    fclose(f);
    return kb;
}

static int is_swap_active(const char *dev_path) {
    FILE *f = fopen("/proc/swaps", "r");
    if (!f) {
        return 0;
    }
    char line[256];
    int active = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, dev_path, strlen(dev_path)) == 0) {
            active = 1;
            break;
        }
    }
    fclose(f);
    return active;
}

static int write_sysfs_str(const char *path, const char *val) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    size_t len = strlen(val);
    ssize_t n = write(fd, val, len);
    int saved = errno;
    close(fd);
    errno = saved;
    return (n == (ssize_t)len) ? 0 : -1;
}

int zram_setup_swap(const char *sysfs_dir, const char *dev_path) {
    if (!sysfs_dir || !dev_path) {
        return -1;
    }
    if (access(sysfs_dir, F_OK) != 0 || access(dev_path, F_OK) != 0) {
        return 1;
    }
    if (is_swap_active(dev_path)) {
        return 1;
    }

    unsigned long long size_bytes = zram_calc_disksize(read_memtotal_kb());
    char path[256];
    char size_str[32];
    snprintf(size_str, sizeof(size_str), "%llu", size_bytes);

    snprintf(path, sizeof(path), "%s/disksize", sysfs_dir);
    if (write_sysfs_str(path, size_str) < 0) {
        return -1;
    }

    long page_sz = sysconf(_SC_PAGESIZE);
    if (page_sz < 4096) {
        page_sz = 4096;
    }

    int fd = open(dev_path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    int hdr_rc = zram_write_swap_header(fd, size_bytes, (unsigned long)page_sz);
    close(fd);
    if (hdr_rc < 0) {
        return -1;
    }

    if (swapon(dev_path, SWAP_FLAG_PREFER | (100 << SWAP_FLAG_PRIO_SHIFT)) < 0) {
        return -1;
    }
    return 0;
}
