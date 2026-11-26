#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t sigchld_received = 0;

/* Marks that at least one child process changed state. */
static void handle_sigchld(int sig) {
    (void)sig;
    sigchld_received = 1;
}

/* Installs signal handlers needed by PID 1. */
static void setup_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigchld;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_NOCLDSTOP;
    if (sigaction(SIGCHLD, &sa, NULL) < 0) {
        printf("[ERR] sigaction(SIGCHLD) failed: %s\n", strerror(errno));
    }
}

/* Reaps all exited children without blocking; reports whether tracked_pid exited. */
static int reap_children(pid_t tracked_pid, int *tracked_status) {
    int tracked_exited = 0;
    sigchld_received = 0;

    while (1) {
        int status = 0;
        pid_t reaped = waitpid(-1, &status, WNOHANG);
        if (reaped > 0) {
            if (reaped == tracked_pid) {
                *tracked_status = status;
                tracked_exited = 1;
            } else {
                printf("[INIT] Reaped orphan child PID %d (status %d)\n", reaped, status);
                fflush(stdout);
            }
            continue;
        }
        if (reaped == 0) {
            break;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == ECHILD) {
            break;
        }
        printf("[ERR] waitpid() failed: %s\n", strerror(errno));
        break;
    }

    return tracked_exited;
}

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

/* Spawns /bin/sh as a child process and reaps all exiting children while waiting. */
static void run_shell(void) {
    sigset_t block_mask, old_mask;
    sigemptyset(&block_mask);
    sigaddset(&block_mask, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &block_mask, &old_mask) < 0) {
        printf("[ERR] sigprocmask() failed: %s\n", strerror(errno));
        sleep(1);
        return;
    }

    pid_t pid = fork();
    if (pid < 0) {
        sigprocmask(SIG_SETMASK, &old_mask, NULL);
        printf("[ERR] fork() failed: %s\n", strerror(errno));
        sleep(1);
        return;
    }

    if (pid == 0) {
        sigprocmask(SIG_SETMASK, &old_mask, NULL);
        char *argv[] = {"/bin/sh", NULL};
        execv("/bin/sh", argv);
        printf("[ERR] Failed to start /bin/sh: %s\n", strerror(errno));
        _exit(1);
    }

    int status = 0;
    sigchld_received = 1;
    while (1) {
        if (sigchld_received && reap_children(pid, &status)) {
            break;
        }
        sigsuspend(&old_mask);
    }
    sigprocmask(SIG_SETMASK, &old_mask, NULL);

    printf("\n[INIT] Shell exited (status %d). Restarting...\n", status);
}

int main(void) {
    setup_signals();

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