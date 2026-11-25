#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

/* Mounts a virtual kernel filesystem, treating an already-mounted target as success. */
static void mount_fs(const char *source, const char *target, const char *fstype) {
    if (mount(source, target, fstype, 0, NULL) == 0) {
        printf("[OK] Mounted %s on %s (%s)\n", source, target, fstype);
    } else if (errno == EBUSY) {
        printf("[OK] %s already mounted by kernel\n", target);
    } else {
        printf("[ERR] Failed to mount %s on %s: %s\n", source, target, strerror(errno));
    }
}

/* Reads the first three lines of /proc/meminfo to verify procfs and inspect RAM. */
static void print_memory_summary(void) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) {
        printf("[ERR] Could not open /proc/meminfo\n");
        return;
    }

    char line[128];
    int shown = 0;
    printf("\n--- System Memory (/proc/meminfo) ---\n");
    while (fgets(line, sizeof(line), f) && shown < 3) {
        printf("  %s", line);
        shown++;
    }
    fclose(f);
}

int main(void) {
    printf("\n");
    printf("========================================\n");
    printf("   Custom OS - Boot Successful!         \n");
    printf("   Running our own /init as PID %d      \n", getpid());
    printf("========================================\n\n");

    mount_fs("proc", "/proc", "proc");
    mount_fs("sysfs", "/sys", "sysfs");
    mount_fs("devtmpfs", "/dev", "devtmpfs");

    print_memory_summary();

    printf("\nSystem is alive. Waiting safely...\n");
    fflush(stdout);

    /*
     * PID 1 must never exit; otherwise the Linux kernel triggers a panic.
     */
    while (1) {
        sleep(1);
    }

    return 0;
}
