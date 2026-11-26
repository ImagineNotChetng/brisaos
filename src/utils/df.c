#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>

static void format_size(unsigned long long kib, int human, char *buf, size_t sz) {
    if (!human) {
        snprintf(buf, sz, "%llu", kib);
        return;
    }
    double v = (double)kib;
    const char *u = "K";
    if (v >= 1024.0 * 1024.0) {
        v /= (1024.0 * 1024.0);
        u = "G";
    } else if (v >= 1024.0) {
        v /= 1024.0;
        u = "M";
    }
    snprintf(buf, sz, "%.1f%s", v, u);
}

static int show_fs(const char *dev, const char *target, int human, int skip_zero) {
    struct statvfs sv;
    if (statvfs(target, &sv) < 0) {
        fprintf(stderr, "df: %s: %s\n", target, strerror(errno));
        return 1;
    }
    if (skip_zero && sv.f_blocks == 0) {
        return 0;
    }

    unsigned long long bsize = sv.f_frsize ? sv.f_frsize : sv.f_bsize;
    unsigned long long total_kib = ((unsigned long long)sv.f_blocks * bsize) / 1024ULL;
    unsigned long long free_kib = ((unsigned long long)sv.f_bfree * bsize) / 1024ULL;
    unsigned long long avail_kib = ((unsigned long long)sv.f_bavail * bsize) / 1024ULL;
    unsigned long long used_kib = total_kib >= free_kib ? (total_kib - free_kib) : 0;
    unsigned long long denom = used_kib + avail_kib;
    unsigned long long pct = denom > 0 ? ((used_kib * 100ULL + denom - 1) / denom) : 0;

    char s_tot[32], s_used[32], s_av[32];
    format_size(total_kib, human, s_tot, sizeof(s_tot));
    format_size(used_kib, human, s_used, sizeof(s_used));
    format_size(avail_kib, human, s_av, sizeof(s_av));

    printf("%-16s %10s %10s %10s %4llu%% %s\n", dev, s_tot, s_used, s_av, pct, target);
    return 0;
}

int main(int argc, char **argv) {
    int human = 0;
    int show_all = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            if (*p == 'h') {
                human = 1;
            } else if (*p == 'a') {
                show_all = 1;
            } else {
                fprintf(stderr, "df: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    printf("%-16s %10s %10s %10s %5s %s\n",
           "Filesystem", human ? "Size" : "1K-blocks", "Used", "Available", "Use%", "Mounted on");

    if (idx < argc) {
        int rc = 0;
        for (int i = idx; i < argc; i++) {
            if (show_fs(argv[i], argv[i], human, 0) != 0) {
                rc = 1;
            }
        }
        return rc;
    }

    FILE *f = fopen("/proc/mounts", "r");
    if (!f) {
        perror("df: /proc/mounts");
        return 1;
    }

    char line[512];
    int rc = 0;
    while (fgets(line, sizeof(line), f)) {
        char dev[128], target[256], fstype[64];
        if (sscanf(line, "%127s %255s %63s", dev, target, fstype) == 3) {
            if (show_fs(dev, target, human, !show_all) != 0) {
                rc = 1;
            }
        }
    }
    fclose(f);
    return rc;
}
