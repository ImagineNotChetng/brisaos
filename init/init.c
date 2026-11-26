#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static volatile sig_atomic_t sigchld_received = 0;
static volatile sig_atomic_t pending_shutdown_sig = 0;

static const int ignored_signals[] = {
    SIGHUP,
    SIGPIPE,
    SIGQUIT,
    SIGTSTP,
    SIGTTIN,
    SIGTTOU,
};

/* Marks that at least one child process changed state. */
static void handle_sigchld(int sig) {
    (void)sig;
    sigchld_received = 1;
}

/* Records the first power/reboot signal received by PID 1. */
static void handle_shutdown_signal(int sig) {
    if (!pending_shutdown_sig) {
        pending_shutdown_sig = sig;
    }
}

/* Configures signal dispositions and Ctrl+Alt+Del behavior for PID 1. */
static void setup_signals(void) {
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof(ignored_signals) / sizeof(ignored_signals[0]); i++) {
        if (sigaction(ignored_signals[i], &sa, NULL) < 0) {
            printf("[ERR] sigaction(ignore %d) failed: %s\n", ignored_signals[i], strerror(errno));
        }
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigchld;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_NOCLDSTOP;
    if (sigaction(SIGCHLD, &sa, NULL) < 0) {
        printf("[ERR] sigaction(SIGCHLD) failed: %s\n", strerror(errno));
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_shutdown_signal;
    sigemptyset(&sa.sa_mask);
    const int shutdown_sigs[] = {SIGTERM, SIGUSR1, SIGUSR2, SIGINT};
    for (size_t i = 0; i < sizeof(shutdown_sigs) / sizeof(shutdown_sigs[0]); i++) {
        if (sigaction(shutdown_sigs[i], &sa, NULL) < 0) {
            printf("[ERR] sigaction(%d) failed: %s\n", shutdown_sigs[i], strerror(errno));
        }
    }

    /* Route Ctrl+Alt+Del to PID 1 as SIGINT instead of an immediate hard reset. */
    if (reboot(RB_DISABLE_CAD) < 0) {
        printf("[ERR] reboot(RB_DISABLE_CAD) failed: %s\n", strerror(errno));
    }
}

/* Restores default signal dispositions for child processes before exec(). */
static void reset_child_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof(ignored_signals) / sizeof(ignored_signals[0]); i++) {
        sigaction(ignored_signals[i], &sa, NULL);
    }
}

/* Reaps any remaining child processes; returns 1 if all children are gone. */
static int reap_all_nonblocking(void) {
    while (1) {
        int status = 0;
        pid_t reaped = waitpid(-1, &status, WNOHANG);
        if (reaped > 0) {
            continue;
        }
        if (reaped == 0) {
            return 0;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == ECHILD) {
            return 1;
        }
        return 1;
    }
}

/* Waits up to max_ms milliseconds for all child processes to exit. */
static int wait_for_children_exit(int max_ms) {
    int elapsed = 0;
    while (elapsed < max_ms) {
        if (reap_all_nonblocking()) {
            return 1;
        }
        usleep(50000);
        elapsed += 50;
    }
    return reap_all_nonblocking();
}

/* Unmounts all mounted filesystems (except /) in reverse mount order. */
static void unmount_filesystems(void) {
    FILE *f = fopen("/proc/mounts", "r");
    if (!f) {
        printf("[ERR] Could not open /proc/mounts for unmount: %s\n", strerror(errno));
        return;
    }

    char targets[64][256];
    char fstypes[64][64];
    size_t count = 0;
    char line[512];

    while (fgets(line, sizeof(line), f) && count < 64) {
        char dev[128];
        if (sscanf(line, "%127s %255s %63s", dev, targets[count], fstypes[count]) == 3) {
            count++;
        }
    }
    fclose(f);

    for (size_t i = count; i > 0; i--) {
        const char *target = targets[i - 1];
        const char *fstype = fstypes[i - 1];

        if (strcmp(target, "/") == 0) {
            if (strcmp(fstype, "rootfs") != 0 &&
                mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL) == 0) {
                printf("[INIT] Remounted / read-only\n");
            }
            continue;
        }

        if (umount(target) == 0) {
            printf("[INIT] Unmounted %s\n", target);
        } else if (errno == EBUSY && umount2(target, MNT_DETACH) == 0) {
            printf("[INIT] Detached busy mount %s\n", target);
        } else {
            printf("[ERR] Failed to unmount %s: %s\n", target, strerror(errno));
        }
    }
}

/* Executes the clean shutdown sequence and poweroff/reboot for a PID 1 signal. */
static void handle_pending_shutdown(int sig) {
    int reboot_cmd = RB_POWER_OFF;

    switch (sig) {
    case SIGTERM:
        printf("\n[INIT] Received SIGTERM: powering off...\n");
        reboot_cmd = RB_POWER_OFF;
        break;
    case SIGUSR1:
        printf("\n[INIT] Received SIGUSR1: powering off...\n");
        reboot_cmd = RB_POWER_OFF;
        break;
    case SIGUSR2:
        printf("\n[INIT] Received SIGUSR2: rebooting...\n");
        reboot_cmd = RB_AUTOBOOT;
        break;
    case SIGINT:
        printf("\n[INIT] Received SIGINT (Ctrl+Alt+Del): rebooting...\n");
        reboot_cmd = RB_AUTOBOOT;
        break;
    default:
        return;
    }

    printf("[INIT] Sending SIGTERM to all processes...\n");
    fflush(stdout);
    kill(-1, SIGTERM);

    if (!wait_for_children_exit(2000)) {
        printf("[INIT] Sending SIGKILL to remaining processes...\n");
        fflush(stdout);
        kill(-1, SIGKILL);
        wait_for_children_exit(500);
    }

    sync();
    unmount_filesystems();
    sync();

    printf("[INIT] %s...\n", reboot_cmd == RB_AUTOBOOT ? "Rebooting" : "Powering off");
    fflush(stdout);
    reboot(reboot_cmd);

    /* Only reached if reboot() fails; PID 1 must never exit. */
    printf("[ERR] reboot() failed: %s\n", strerror(errno));
    fflush(stdout);
    pending_shutdown_sig = 0;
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

/* Creates a directory if it does not already exist. */
static void ensure_dir(const char *path, mode_t mode) {
    if (mkdir(path, mode) < 0 && errno != EEXIST) {
        printf("[ERR] Failed to create %s: %s\n", path, strerror(errno));
    }
}

/* Creates a symbolic link if it does not already exist. */
static void ensure_symlink(const char *target, const char *linkpath) {
    if (symlink(target, linkpath) < 0 && errno != EEXIST) {
        printf("[ERR] Failed to symlink %s -> %s: %s\n", linkpath, target, strerror(errno));
    }
}

/* Mounts a virtual kernel filesystem, treating an already-mounted target as success. */
static void mount_fs(const char *source, const char *target, const char *fstype,
                     unsigned long flags, const char *data) {
    if (mount(source, target, fstype, flags, data) == 0) {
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
    sigaddset(&block_mask, SIGTERM);
    sigaddset(&block_mask, SIGUSR1);
    sigaddset(&block_mask, SIGUSR2);
    sigaddset(&block_mask, SIGINT);
    if (sigprocmask(SIG_BLOCK, &block_mask, &old_mask) < 0) {
        printf("[ERR] sigprocmask() failed: %s\n", strerror(errno));
        sleep(1);
        return;
    }

    if (pending_shutdown_sig) {
        int sig = pending_shutdown_sig;
        sigprocmask(SIG_SETMASK, &old_mask, NULL);
        handle_pending_shutdown(sig);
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
        reset_child_signals();
        sigprocmask(SIG_SETMASK, &old_mask, NULL);
        char *argv[] = {"/bin/sh", NULL};
        execv("/bin/sh", argv);
        printf("[ERR] Failed to start /bin/sh: %s\n", strerror(errno));
        _exit(1);
    }

    int status = 0;
    sigchld_received = 1;
    while (1) {
        if (pending_shutdown_sig) {
            int sig = pending_shutdown_sig;
            sigprocmask(SIG_SETMASK, &old_mask, NULL);
            handle_pending_shutdown(sig);
            return;
        }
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

    mount_fs("proc", "/proc", "proc", 0, NULL);
    mount_fs("sysfs", "/sys", "sysfs", 0, NULL);
    mount_fs("devtmpfs", "/dev", "devtmpfs", 0, NULL);

    ensure_dir("/dev/pts", 0755);
    ensure_dir("/dev/shm", 01777);
    ensure_dir("/tmp", 01777);
    ensure_dir("/run", 0755);

    mount_fs("devpts", "/dev/pts", "devpts", 0, "mode=0620");
    mount_fs("tmpfs", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
    mount_fs("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
    mount_fs("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");

    ensure_symlink("/proc/self/fd", "/dev/fd");
    ensure_symlink("/proc/self/fd/0", "/dev/stdin");
    ensure_symlink("/proc/self/fd/1", "/dev/stdout");
    ensure_symlink("/proc/self/fd/2", "/dev/stderr");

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