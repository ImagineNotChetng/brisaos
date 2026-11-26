#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <string.h>

/* Lists loaded kernel modules from /proc/modules. */
int main(void) {
    FILE *f = fopen("/proc/modules", "r");
    if (!f) {
        perror("lsmod: /proc/modules");
        return 1;
    }

    printf("%-24s %8s  %s\n", "Module", "Size", "Used by");
    char line[512], name[64], users[384];
    unsigned long size;
    int refs;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%63s %lu %d %383s", name, &size, &refs, users) != 4) {
            continue;
        }
        size_t len = strlen(users);
        if (users[0] == '-') {
            users[0] = '\0';
        } else if (len > 0 && users[len - 1] == ',') {
            users[len - 1] = '\0';
        }
        printf("%-24s %8lu  %d %s\n", name, size, refs, users);
    }
    fclose(f);
    return 0;
}
