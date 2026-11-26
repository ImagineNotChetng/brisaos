#include <stdio.h>
#include <string.h>

enum unit_mode {
    UNIT_KIB = 0,
    UNIT_BYTES,
    UNIT_MIB,
    UNIT_HUMAN
};

static void format_val(unsigned long long kib, enum unit_mode mode, char *buf, size_t sz) {
    if (mode == UNIT_BYTES) {
        snprintf(buf, sz, "%llu", kib * 1024ULL);
    } else if (mode == UNIT_MIB) {
        snprintf(buf, sz, "%llu", kib / 1024ULL);
    } else if (mode == UNIT_HUMAN) {
        double val = (double)kib;
        const char *u = "Ki";
        if (val >= 1024.0 * 1024.0) {
            val /= (1024.0 * 1024.0);
            u = "Gi";
        } else if (val >= 1024.0) {
            val /= 1024.0;
            u = "Mi";
        }
        snprintf(buf, sz, "%.1f%s", val, u);
    } else {
        snprintf(buf, sz, "%llu", kib);
    }
}

int main(int argc, char **argv) {
    enum unit_mode mode = UNIT_KIB;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-b") == 0) {
            mode = UNIT_BYTES;
        } else if (strcmp(argv[i], "-k") == 0) {
            mode = UNIT_KIB;
        } else if (strcmp(argv[i], "-m") == 0) {
            mode = UNIT_MIB;
        } else if (strcmp(argv[i], "-h") == 0) {
            mode = UNIT_HUMAN;
        } else {
            fprintf(stderr, "Usage: free [-b|-k|-m|-h]\n");
            return 1;
        }
    }

    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) {
        perror("free: /proc/meminfo");
        return 1;
    }

    unsigned long long mem_total = 0, mem_free = 0, mem_avail = 0;
    unsigned long long buffers = 0, cached = 0, shmem = 0, sreclaim = 0;
    unsigned long long swap_total = 0, swap_free = 0;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        unsigned long long v = 0;
        if (sscanf(line, "MemTotal: %llu kB", &v) == 1) {
            mem_total = v;
        } else if (sscanf(line, "MemFree: %llu kB", &v) == 1) {
            mem_free = v;
        } else if (sscanf(line, "MemAvailable: %llu kB", &v) == 1) {
            mem_avail = v;
        } else if (sscanf(line, "Buffers: %llu kB", &v) == 1) {
            buffers = v;
        } else if (sscanf(line, "Cached: %llu kB", &v) == 1) {
            cached = v;
        } else if (sscanf(line, "Shmem: %llu kB", &v) == 1) {
            shmem = v;
        } else if (sscanf(line, "SReclaimable: %llu kB", &v) == 1) {
            sreclaim = v;
        } else if (sscanf(line, "SwapTotal: %llu kB", &v) == 1) {
            swap_total = v;
        } else if (sscanf(line, "SwapFree: %llu kB", &v) == 1) {
            swap_free = v;
        }
    }
    fclose(f);

    unsigned long long buff_cache = buffers + cached + sreclaim;
    unsigned long long mem_used =
        (mem_total > mem_free + buff_cache) ? (mem_total - mem_free - buff_cache) : 0;
    unsigned long long swap_used = (swap_total > swap_free) ? (swap_total - swap_free) : 0;

    char c_tot[32], c_used[32], c_free[32], c_sh[32], c_bc[32], c_av[32];
    format_val(mem_total, mode, c_tot, sizeof(c_tot));
    format_val(mem_used, mode, c_used, sizeof(c_used));
    format_val(mem_free, mode, c_free, sizeof(c_free));
    format_val(shmem, mode, c_sh, sizeof(c_sh));
    format_val(buff_cache, mode, c_bc, sizeof(c_bc));
    format_val(mem_avail, mode, c_av, sizeof(c_av));

    printf("%-8s %11s %11s %11s %11s %11s %11s\n",
           "", "total", "used", "free", "shared", "buff/cache", "available");
    printf("%-8s %11s %11s %11s %11s %11s %11s\n",
           "Mem:", c_tot, c_used, c_free, c_sh, c_bc, c_av);

    format_val(swap_total, mode, c_tot, sizeof(c_tot));
    format_val(swap_used, mode, c_used, sizeof(c_used));
    format_val(swap_free, mode, c_free, sizeof(c_free));
    printf("%-8s %11s %11s %11s\n", "Swap:", c_tot, c_used, c_free);
    return 0;
}
