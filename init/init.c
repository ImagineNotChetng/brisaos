#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/wait.h>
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

/* Spawns /bin/sh as a child process and waits for it to exit. */
static void run_shell(void) {
    pid_t pid = fork();
    if (pid < 0) {
        printf("[ERR] fork() failed: %s\n", strerror(errno));
        sleep(1);
        return;
    }

    if (pid == 0) {
        char *argv[] = {"/bin/sh", NULL};
        execv("/bin/sh", argv);
        printf("[ERR] Failed to start /bin/sh: %s\n", strerror(errno));
        _exit(1);
    }

    int status = 0;
    waitpid(pid, &status, 0);
    printf("\n[INIT] Shell exited (status %d). Restarting...\n", status);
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
    fflush(stdout);

    /*
     * PID 1 must never exit; keep respawning our shell cleanly.
     */
    while (1) {
        run_shell();
    }

    return 0;
}