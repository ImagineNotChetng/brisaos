#include <stdio.h>

int main(void) {
    FILE *f = fopen("/proc/uptime", "r");
    if (!f) {
        perror("uptime: /proc/uptime");
        return 1;
    }

    double up_sec = 0.0;
    if (fscanf(f, "%lf", &up_sec) != 1) {
        fprintf(stderr, "uptime: could not parse /proc/uptime\n");
        fclose(f);
        return 1;
    }
    fclose(f);

    unsigned long total_sec = (unsigned long)up_sec;
    unsigned long days = total_sec / 86400UL;
    unsigned long hours = (total_sec % 86400UL) / 3600UL;
    unsigned long mins = (total_sec % 3600UL) / 60UL;
    unsigned long secs = total_sec % 60UL;

    double l1 = 0.0, l5 = 0.0, l15 = 0.0;
    int have_load = 0;
    FILE *lf = fopen("/proc/loadavg", "r");
    if (lf) {
        if (fscanf(lf, "%lf %lf %lf", &l1, &l5, &l15) == 3) {
            have_load = 1;
        }
        fclose(lf);
    }

    if (days > 0) {
        printf("up %lu days, %lu:%02lu:%02lu (%.2fs)", days, hours, mins, secs, up_sec);
    } else if (hours > 0) {
        printf("up %lu:%02lu:%02lu (%.2fs)", hours, mins, secs, up_sec);
    } else {
        printf("up %lu:%02lu (%.2fs)", mins, secs, up_sec);
    }

    if (have_load) {
        printf(", load average: %.2f, %.2f, %.2f", l1, l5, l15);
    }
    putchar('\n');
    return 0;
}
