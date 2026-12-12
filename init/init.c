#define _GNU_SOURCE

#include "fstab.h"
#include "persistlog.h"
#include "rootdev.h"
#include "rtc.h"
#include "service.h"
#include "zram.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/swap.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t sigchld_received = 0;
static volatile sig_atomic_t pending_shutdown_sig = 0;
static int kmsg_fd = -1;
static int init_log_fd = -1;

#define INIT_LOG_PATH "/var/log/init.log"
#define KERN_LOG_PATH "/var/log/kern.log"
#define PERSIST_LOG_MAX_BYTES 65536
#define PERSIST_LOG_KEEP 3

static const int ignored_signals[] = {
    SIGHUP,
    SIGPIPE,
    SIGQUIT,
    SIGTSTP,
    SIGTTIN,
    SIGTTOU,
};

/* Opens /dev/kmsg for writing kernel-ring-buffer log records. */
static void open_kmsg(void) {
    if (kmsg_fd >= 0) {
        return;
    }
    kmsg_fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
}

/* Opens /var/log/init.log for persistent appending (skipped if read-only). */
static void open_init_log(void) {
    if (init_log_fd >= 0) {
        return;
    }
    init_log_fd = persistlog_open_append(INIT_LOG_PATH, PERSIST_LOG_MAX_BYTES, PERSIST_LOG_KEEP);
    if (init_log_fd >= 0) {
        static const char banner[] = "=== BrisaOS init log ===\n";
        ssize_t w = write(init_log_fd, banner, sizeof(banner) - 1);
        (void)w;
    }
}

/* Flushes and closes /var/log/init.log so / can remount read-only on shutdown. */
static void close_init_log(void) {
    if (init_log_fd >= 0) {
        fsync(init_log_fd);
        close(init_log_fd);
        init_log_fd = -1;
    }
}

/* Logs a formatted line to stdout, /dev/kmsg, and /var/log/init.log when available. */
static void init_log(const char *fmt, ...) {
    char msg[512];
    va_list ap;

    va_start(ap, fmt);
    int len = vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    if (len <= 0) {
        return;
    }
    if ((size_t)len >= sizeof(msg)) {
        len = (int)(sizeof(msg) - 1);
    }

    fputs(msg, stdout);
    fputc('\n', stdout);
    fflush(stdout);

    if (kmsg_fd >= 0) {
        char kbuf[528];
        int klen = snprintf(kbuf, sizeof(kbuf), "<7>%s\n", msg);
        if (klen > 0) {
            size_t total = (size_t)klen < sizeof(kbuf) ? (size_t)klen : sizeof(kbuf) - 1;
            ssize_t written = write(kmsg_fd, kbuf, total);
            (void)written;
        }
    }

    if (init_log_fd >= 0) {
        char fbuf[520];
        int flen = snprintf(fbuf, sizeof(fbuf), "%s\n", msg);
        if (flen > 0) {
            size_t total = (size_t)flen < sizeof(fbuf) ? (size_t)flen : sizeof(fbuf) - 1;
            ssize_t written = write(init_log_fd, fbuf, total);
            (void)written;
        }
    }
}

/* Returns monotonic clock time in milliseconds. */
static long long monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000L);
}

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
            init_log("[ERR] sigaction(ignore %d) failed: %s", ignored_signals[i], strerror(errno));
        }
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigchld;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_NOCLDSTOP;
    if (sigaction(SIGCHLD, &sa, NULL) < 0) {
        init_log("[ERR] sigaction(SIGCHLD) failed: %s", strerror(errno));
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_shutdown_signal;
    sigemptyset(&sa.sa_mask);
    const int shutdown_sigs[] = {SIGTERM, SIGUSR1, SIGUSR2, SIGINT};
    for (size_t i = 0; i < sizeof(shutdown_sigs) / sizeof(shutdown_sigs[0]); i++) {
        if (sigaction(shutdown_sigs[i], &sa, NULL) < 0) {
            init_log("[ERR] sigaction(%d) failed: %s", shutdown_sigs[i], strerror(errno));
        }
    }

    /* Route Ctrl+Alt+Del to PID 1 as SIGINT instead of an immediate hard reset. */
    if (reboot(RB_DISABLE_CAD) < 0) {
        init_log("[ERR] reboot(RB_DISABLE_CAD) failed: %s", strerror(errno));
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

/* Writes a supervised service PID file into /run/<name>.pid when available. */
static void write_pid_file(const char *name, pid_t pid) {
    char path[128];
    int n = snprintf(path, sizeof(path), "/run/%s.pid", name);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return;
    }
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        return;
    }
    char buf[32];
    int blen = snprintf(buf, sizeof(buf), "%d\n", (int)pid);
    if (blen > 0) {
        ssize_t written = write(fd, buf, (size_t)blen);
        (void)written;
    }
    close(fd);
}

/* Removes a supervised service PID file from /run/<name>.pid. */
static void remove_pid_file(const char *name) {
    char path[128];
    int n = snprintf(path, sizeof(path), "/run/%s.pid", name);
    if (n > 0 && (size_t)n < sizeof(path)) {
        unlink(path);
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
        init_log("[ERR] Could not open /proc/mounts for unmount: %s", strerror(errno));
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
                init_log("[INIT] Remounted / read-only");
            }
            continue;
        }

        if (umount(target) == 0) {
            init_log("[INIT] Unmounted %s", target);
        } else if (errno == EBUSY && umount2(target, MNT_DETACH) == 0) {
            init_log("[INIT] Detached busy mount %s", target);
        } else {
            init_log("[ERR] Failed to unmount %s: %s", target, strerror(errno));
        }
    }
}

/* Notifies running supervised services before global SIGTERM/SIGKILL. */
static void stop_services(struct service_runtime *services, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (services[i].state == SVC_RUNNING && services[i].pid > 0) {
            init_log("[INIT] Stopping service '%s' (PID %d)...", services[i].def.name,
                     services[i].pid);
            kill(services[i].pid, SIGTERM);
            remove_pid_file(services[i].def.name);
        }
    }
}

/* Executes the clean shutdown sequence and poweroff/reboot for a PID 1 signal. */
static void handle_pending_shutdown(int sig, struct service_runtime *services, size_t count) {
    int reboot_cmd = RB_POWER_OFF;

    putchar('\n');
    switch (sig) {
    case SIGTERM:
        init_log("[INIT] Received SIGTERM: powering off...");
        reboot_cmd = RB_POWER_OFF;
        break;
    case SIGUSR1:
        init_log("[INIT] Received SIGUSR1: powering off...");
        reboot_cmd = RB_POWER_OFF;
        break;
    case SIGUSR2:
        init_log("[INIT] Received SIGUSR2: rebooting...");
        reboot_cmd = RB_AUTOBOOT;
        break;
    case SIGINT:
        init_log("[INIT] Received SIGINT (Ctrl+Alt+Del): rebooting...");
        reboot_cmd = RB_AUTOBOOT;
        break;
    default:
        return;
    }

    stop_services(services, count);

    init_log("[INIT] Sending SIGTERM to all processes...");
    kill(-1, SIGTERM);

    if (!wait_for_children_exit(2000)) {
        init_log("[INIT] Sending SIGKILL to remaining processes...");
        kill(-1, SIGKILL);
        wait_for_children_exit(500);
    }

    sync();
    swapoff("/dev/zram0");
    close_init_log();
    unmount_filesystems();
    sync();

    init_log("[INIT] %s...", reboot_cmd == RB_AUTOBOOT ? "Rebooting" : "Powering off");
    if (kmsg_fd >= 0) {
        close(kmsg_fd);
        kmsg_fd = -1;
    }
    reboot(reboot_cmd);

    /* Only reached if reboot() fails; PID 1 must never exit. */
    open_kmsg();
    init_log("[ERR] reboot() failed: %s", strerror(errno));
    pending_shutdown_sig = 0;
}

/* Launches a single service child process, optionally bound to a tty device. */
static void start_service(struct service_runtime *svc, const sigset_t *child_mask) {
    char exec_buf[SVC_EXEC_MAX];
    char *argv[SVC_ARGS_MAX];

    if (service_split_args(svc->def.exec, exec_buf, sizeof(exec_buf), argv, SVC_ARGS_MAX) < 0) {
        init_log("[ERR] Invalid exec line for service '%s'", svc->def.name);
        svc->state = SVC_DONE;
        return;
    }

    pid_t pid = fork();
    if (pid < 0) {
        init_log("[ERR] fork() failed for service '%s': %s", svc->def.name, strerror(errno));
        svc->state = SVC_BACKOFF;
        svc->backoff_ms = service_next_backoff_ms(svc->backoff_ms, 0);
        svc->next_start_ms = monotonic_ms() + svc->backoff_ms;
        return;
    }

    if (pid == 0) {
        reset_child_signals();
        sigprocmask(SIG_SETMASK, child_mask, NULL);
        if (kmsg_fd >= 0) {
            close(kmsg_fd);
        }
        if (init_log_fd >= 0) {
            close(init_log_fd);
        }

        if (svc->def.tty[0] != '\0') {
            setsid();
            int fd = open(svc->def.tty, O_RDWR);
            if (fd < 0) {
                _exit(126);
            }
            ioctl(fd, TIOCSCTTY, 1);
            dup2(fd, STDIN_FILENO);
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) {
                close(fd);
            }
        }

        execv(argv[0], argv);
        _exit(127);
    }

    svc->pid = pid;
    svc->state = SVC_RUNNING;
    svc->started_at_ms = monotonic_ms();
    write_pid_file(svc->def.name, pid);
    init_log("[INIT] Started service '%s' (PID %d)", svc->def.name, pid);
}

/* Reaps all exited children without blocking and updates matching service states. */
static void reap_children_supervisor(struct service_runtime *services, size_t count) {
    sigchld_received = 0;

    while (1) {
        int status = 0;
        pid_t reaped = waitpid(-1, &status, WNOHANG);
        if (reaped > 0) {
            int matched = 0;
            for (size_t i = 0; i < count; i++) {
                if (services[i].pid == reaped) {
                    matched = 1;
                    remove_pid_file(services[i].def.name);
                    service_on_exit(&services[i], status, monotonic_ms());
                    if (services[i].state == SVC_BACKOFF) {
                        init_log("[INIT] Service '%s' (PID %d) exited (status %d), restarting in %dms",
                                 services[i].def.name, reaped, status, services[i].backoff_ms);
                    } else {
                        init_log("[INIT] Service '%s' (PID %d) exited (status %d), stopped",
                                 services[i].def.name, reaped, status);
                    }
                    break;
                }
            }
            if (!matched) {
                init_log("[INIT] Reaped orphan child PID %d (status %d)", reaped, status);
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
        init_log("[ERR] waitpid() failed: %s", strerror(errno));
        break;
    }
}

/* Creates a directory if it does not already exist. */
static void ensure_dir(const char *path, mode_t mode) {
    if (mkdir(path, mode) < 0 && errno != EEXIST) {
        init_log("[ERR] Failed to create %s: %s", path, strerror(errno));
    }
}

/* Creates a symbolic link if it does not already exist. */
static void ensure_symlink(const char *target, const char *linkpath) {
    if (symlink(target, linkpath) < 0 && errno != EEXIST) {
        init_log("[ERR] Failed to symlink %s -> %s: %s", linkpath, target, strerror(errno));
    }
}

/* Mounts a virtual kernel filesystem, treating an already-mounted target as success. */
static void mount_fs(const char *source, const char *target, const char *fstype,
                     unsigned long flags, const char *data) {
    if (mount(source, target, fstype, flags, data) == 0) {
        init_log("[OK] Mounted %s on %s (%s)", source, target, fstype);
    } else if (errno == EBUSY) {
        init_log("[OK] %s already mounted by kernel", target);
    } else {
        init_log("[ERR] Failed to mount %s on %s: %s", source, target, strerror(errno));
    }
}

/* Mounts all entries in /etc/fstab (or falls back to defaults when absent). */
static void mount_fstab_entries(void) {
    struct fstab_entry entries[FSTAB_MAX_ENTRIES];
    size_t count = 0;

    if (access("/etc/fstab", R_OK) != 0) {
        ensure_dir("/dev/pts", 0755);
        ensure_dir("/dev/shm", 01777);
        ensure_dir("/tmp", 01777);
        ensure_dir("/run", 0755);
        mount_fs("devpts", "/dev/pts", "devpts", 0, "mode=0620");
        mount_fs("tmpfs", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
        mount_fs("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
        mount_fs("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");
        return;
    }

    if (fstab_parse_file("/etc/fstab", entries, FSTAB_MAX_ENTRIES, &count) < 0) {
        init_log("[ERR] Failed to parse /etc/fstab");
        return;
    }

    for (size_t i = 0; i < count; i++) {
        const struct fstab_entry *e = &entries[i];
        if (strcmp(e->mountpoint, "/") == 0 || strcmp(e->fstype, "swap") == 0) {
            continue;
        }

        unsigned long flags = 0;
        char data[256];
        int nofail = 0;
        fstab_parse_options(e->options, &flags, data, sizeof(data), &nofail);

        char resolved[256];
        const char *source = e->fs_spec;
        if (strncmp(source, "LABEL=", 6) == 0 || strncmp(source, "UUID=", 5) == 0) {
            if (resolve_root_device(source, resolved, sizeof(resolved), 200) < 0) {
                if (!nofail) {
                    init_log("[ERR] fstab device '%s' not found", source);
                }
                continue;
            }
            source = resolved;
        } else if (strncmp(source, "/dev/", 5) == 0 && access(source, F_OK) != 0) {
            if (!nofail) {
                init_log("[ERR] fstab device '%s' not found", source);
            }
            continue;
        }

        mode_t dir_mode = strstr(e->options, "mode=1777") ? 01777 : 0755;
        ensure_dir(e->mountpoint, dir_mode);

        const char *data_arg = data[0] != '\0' ? data : NULL;
        if (mount(source, e->mountpoint, e->fstype, flags, data_arg) == 0) {
            init_log("[OK] Mounted %s on %s (%s)", source, e->mountpoint, e->fstype);
        } else if (errno == EBUSY) {
            init_log("[OK] %s already mounted", e->mountpoint);
        } else if (!nofail) {
            init_log("[ERR] Failed to mount %s on %s: %s", source, e->mountpoint, strerror(errno));
        }
    }
}

/* Sets the system clock from the hardware clock (/dev/rtc0, kept in UTC). */
static void set_clock_from_rtc(void) {
    time_t now;
    if (rtc_set_system_clock("/dev/rtc0", &now) < 0) {
        init_log("[ERR] Could not set system clock from /dev/rtc0: %s", strerror(errno));
        return;
    }
    struct tm tm;
    char buf[32];
    gmtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    init_log("[OK] System clock set from RTC: %s UTC", buf);
}

/* Sets the kernel hostname from /etc/hostname (fallback: "brisa"). */
static void configure_hostname(void) {
    char hostname[65] = "brisa";
    FILE *f = fopen("/etc/hostname", "r");
    if (f) {
        char buf[65];
        if (fgets(buf, sizeof(buf), f)) {
            buf[strcspn(buf, " \t\r\n")] = '\0';
            if (buf[0] != '\0') {
                snprintf(hostname, sizeof(hostname), "%s", buf);
            }
        }
        fclose(f);
    }

    if (sethostname(hostname, strlen(hostname)) == 0) {
        init_log("[OK] Hostname set to '%s'", hostname);
    } else {
        init_log("[ERR] sethostname(%s) failed: %s", hostname, strerror(errno));
    }
}

/* Forward declaration for graphics detection before supervise_services(). */
static int read_proc_cmdline(char *out, size_t out_sz);

/* Returns 1 when a DRM/KMS device, tty1, and /bin/compositor are available (unless 'nogfx'). */
static int detect_graphics_available(void) {
    char cmdline[1024];
    if (read_proc_cmdline(cmdline, sizeof(cmdline)) == 0 && cmdline_has_flag(cmdline, "nogfx")) {
        init_log("[INIT] Graphics disabled via kernel cmdline (nogfx); using text console");
        return 0;
    }

    struct stat st;
    if (stat("/dev/dri/card0", &st) != 0 || !S_ISCHR(st.st_mode)) {
        return 0;
    }
    if (access("/dev/tty1", R_OK | W_OK) != 0 || access("/bin/compositor", X_OK) != 0) {
        return 0;
    }
    return 1;
}

/* Sets the baseline environment variables inherited by all child processes. */
static void configure_environment(int graphics_available) {
    setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);
    setenv("HOME", "/root", 1);
    setenv("TERM", "linux", 1);
    setenv("SHELL", "/bin/bash", 1);
    setenv("LC_CTYPE", "C.UTF-8", 1);
    setenv("XDG_RUNTIME_DIR", "/run/user/0", 1);
    if (graphics_available) {
        setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    }
}

/* Reads the first three lines of /proc/meminfo to verify procfs and inspect RAM. */
static void print_memory_summary(void) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) {
        init_log("[ERR] Could not open /proc/meminfo");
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

/* Loads /etc/services.d unit files (or falls back to /bin/sh) and supervises them forever. */
static void supervise_services(int graphics_available) {
    struct service_runtime services[SVC_MAX_SERVICES];
    size_t count = 0;

    if (service_load_dir("/etc/services.d", services, SVC_MAX_SERVICES, &count) < 0 || count == 0) {
        memset(&services[0], 0, sizeof(services[0]));
        snprintf(services[0].def.name, sizeof(services[0].def.name), "sh");
        snprintf(services[0].def.exec, sizeof(services[0].def.exec), "/bin/sh");
        services[0].def.restart = RESTART_ALWAYS;
        services[0].state = SVC_STOPPED;
        services[0].pid = -1;
        count = 1;
        init_log("[INIT] No /etc/services.d units found; using fallback /bin/sh");
    } else {
        if (service_has_cycle(services, count)) {
            init_log("[ERR] Dependency cycle detected in /etc/services.d");
        }
        for (size_t i = 0; i < count; i++) {
            if (!service_condition_matches(services[i].def.condition, graphics_available)) {
                services[i].state = SVC_DONE;
                init_log("[INIT] Skipping service '%s' (condition not met)", services[i].def.name);
            }
        }
    }

    sigset_t block_mask, old_mask;
    sigemptyset(&block_mask);
    sigaddset(&block_mask, SIGCHLD);
    sigaddset(&block_mask, SIGTERM);
    sigaddset(&block_mask, SIGUSR1);
    sigaddset(&block_mask, SIGUSR2);
    sigaddset(&block_mask, SIGINT);
    if (sigprocmask(SIG_BLOCK, &block_mask, &old_mask) < 0) {
        init_log("[ERR] sigprocmask() failed: %s", strerror(errno));
        while (1) {
            pause();
        }
    }

    while (1) {
        if (pending_shutdown_sig) {
            int sig = pending_shutdown_sig;
            sigprocmask(SIG_SETMASK, &old_mask, NULL);
            handle_pending_shutdown(sig, services, count);
            sigprocmask(SIG_BLOCK, &block_mask, &old_mask);
            continue;
        }

        if (sigchld_received) {
            reap_children_supervisor(services, count);
        }

        long long now = monotonic_ms();
        int progressed = 1;
        while (progressed) {
            progressed = 0;
            for (size_t i = 0; i < count; i++) {
                if (services[i].state == SVC_STOPPED && service_deps_ready(services, count, i)) {
                    start_service(&services[i], &old_mask);
                    progressed = 1;
                } else if (services[i].state == SVC_BACKOFF && now >= services[i].next_start_ms) {
                    start_service(&services[i], &old_mask);
                    progressed = 1;
                }
            }
        }

        long long next_wakeup = service_next_wakeup_ms(services, count);
        struct timespec ts;
        struct timespec *ts_ptr = NULL;
        if (next_wakeup >= 0) {
            long long delay_ms = next_wakeup - monotonic_ms();
            if (delay_ms <= 0) {
                continue;
            }
            ts.tv_sec = (time_t)(delay_ms / 1000);
            ts.tv_nsec = (long)((delay_ms % 1000) * 1000000L);
            ts_ptr = &ts;
        }

        ppoll(NULL, 0, ts_ptr, &old_mask);
    }
}

/* Returns 1 if PID 1 is currently running on the in-memory initramfs root. */
static int is_initramfs_root(void) {
    struct stat st;
    if (stat("/", &st) < 0) {
        return 0;
    }
    return major(st.st_dev) == 0;
}

/* Recursively deletes initramfs files before switch_root without crossing mounts. */
static void cleanup_initramfs_dir(const char *dir_path, dev_t root_dev, int depth) {
    if (depth >= 16) {
        return;
    }

    DIR *d = opendir(dir_path);
    if (!d) {
        return;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }

        char child[512];
        int n;
        if (strcmp(dir_path, "/") == 0) {
            n = snprintf(child, sizeof(child), "/%s", ent->d_name);
        } else {
            n = snprintf(child, sizeof(child), "%s/%s", dir_path, ent->d_name);
        }
        if (n <= 0 || (size_t)n >= sizeof(child)) {
            continue;
        }
        if (strcmp(child, "/newroot") == 0) {
            continue;
        }

        struct stat st;
        if (lstat(child, &st) < 0 || st.st_dev != root_dev) {
            continue;
        }

        if (S_ISDIR(st.st_mode)) {
            cleanup_initramfs_dir(child, root_dev, depth + 1);
            rmdir(child);
        } else {
            unlink(child);
        }
    }

    closedir(d);
}

/* Reads /proc/cmdline into out; returns 0 on success, -1 on failure. */
static int read_proc_cmdline(char *out, size_t out_sz) {
    FILE *f = fopen("/proc/cmdline", "r");
    if (!f) {
        out[0] = '\0';
        return -1;
    }
    size_t n = fread(out, 1, out_sz - 1, f);
    fclose(f);
    out[n] = '\0';
    return 0;
}

/* Runs /sbin/e2fsck -p on dev_path before mounting it. */
static enum fsck_result run_fsck_ext4(const char *dev_path) {
    if (access("/sbin/e2fsck", X_OK) != 0) {
        init_log("[ERR] /sbin/e2fsck not found; skipping check");
        return FSCK_FAILED;
    }

    pid_t pid = fork();
    if (pid < 0) {
        init_log("[ERR] fork() for e2fsck failed: %s", strerror(errno));
        return FSCK_FAILED;
    }

    if (pid == 0) {
        reset_child_signals();
        if (kmsg_fd >= 0) {
            close(kmsg_fd);
        }
        if (init_log_fd >= 0) {
            close(init_log_fd);
        }
        char *const argv[] = {"/sbin/e2fsck", "-p", (char *)dev_path, NULL};
        execv("/sbin/e2fsck", argv);
        _exit(127);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            return FSCK_FAILED;
        }
    }
    return fsck_interpret_status(status);
}

/* Mounts the requested disk rootfs and switch_root's PID 1 into it. */
static void try_switch_root(const char *root_spec, int force_ro) {
    char dev_path[256];
    init_log("[INIT] Resolving root=%s...", root_spec);
    if (resolve_root_device(root_spec, dev_path, sizeof(dev_path), 5000) < 0) {
        init_log("[ERR] Root device '%s' not found", root_spec);
        return;
    }

    unsigned long mount_flags = force_ro ? MS_RDONLY : 0;
    enum fsck_result fsck_rc = run_fsck_ext4(dev_path);
    if (fsck_rc == FSCK_OK) {
        init_log("[OK] Filesystem check passed (%s)", dev_path);
    } else if (fsck_rc == FSCK_REPAIRED) {
        init_log("[INIT] Filesystem check repaired errors (%s)", dev_path);
    } else {
        init_log("[ERR] Filesystem check failed (%s); mounting read-only", dev_path);
        mount_flags |= MS_RDONLY;
    }

    ensure_dir("/newroot", 0755);
    if (mount(dev_path, "/newroot", "ext4", mount_flags, NULL) < 0) {
        if (!(mount_flags & MS_RDONLY) &&
            mount(dev_path, "/newroot", "ext4", mount_flags | MS_RDONLY, NULL) == 0) {
            init_log("[ERR] Read-write mount failed; fell back to read-only (%s)", dev_path);
        } else {
            init_log("[ERR] Failed to mount %s on /newroot: %s", dev_path, strerror(errno));
            return;
        }
    }

    const char *target_init = NULL;
    if (access("/newroot/sbin/init", X_OK) == 0) {
        target_init = "/sbin/init";
    } else if (access("/newroot/init", X_OK) == 0) {
        target_init = "/init";
    } else {
        init_log("[ERR] No executable /sbin/init or /init found on %s", dev_path);
        umount("/newroot");
        return;
    }

    init_log("[INIT] Switching root to %s (ext4)...", dev_path);
    fflush(stdout);

    if (kmsg_fd >= 0) {
        close(kmsg_fd);
        kmsg_fd = -1;
    }

    umount("/proc");
    umount("/sys");
    if (mount("/dev", "/newroot/dev", NULL, MS_MOVE, NULL) < 0) {
        umount2("/dev", MNT_DETACH);
    }

    struct stat root_st;
    if (stat("/", &root_st) == 0) {
        cleanup_initramfs_dir("/", root_st.st_dev, 0);
    }

    if (chdir("/newroot") < 0 ||
        mount(".", "/", NULL, MS_MOVE, NULL) < 0 ||
        chroot(".") < 0 ||
        chdir("/") < 0) {
        mount_fs("proc", "/proc", "proc", 0, NULL);
        mount_fs("sysfs", "/sys", "sysfs", 0, NULL);
        mount_fs("devtmpfs", "/dev", "devtmpfs", 0, NULL);
        open_kmsg();
        init_log("[ERR] switch_root failed: %s", strerror(errno));
        return;
    }

    char *const new_argv[] = {(char *)target_init, NULL};
    execv(target_init, new_argv);

    mount_fs("proc", "/proc", "proc", 0, NULL);
    mount_fs("sysfs", "/sys", "sysfs", 0, NULL);
    mount_fs("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    open_kmsg();
    init_log("[ERR] execv(%s) after switch_root failed: %s", target_init, strerror(errno));
}

int main(void) {
    setup_signals();

    if (is_initramfs_root()) {
        mount("proc", "/proc", "proc", 0, NULL);
        char cmdline[1024];
        char root_spec[128];
        if (read_proc_cmdline(cmdline, sizeof(cmdline)) == 0 &&
            cmdline_get_root(cmdline, root_spec, sizeof(root_spec)) == 1) {
            mount("sysfs", "/sys", "sysfs", 0, NULL);
            mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
            open_kmsg();
            try_switch_root(root_spec, cmdline_has_flag(cmdline, "ro"));
        }
    }

    printf("\n");
    printf("========================================\n");
    printf("   Custom OS - Boot Successful!         \n");
    printf("   Running our own /init as PID %d      \n", getpid());
    printf("========================================\n\n");

    mount_fs("proc", "/proc", "proc", 0, NULL);
    mount_fs("sysfs", "/sys", "sysfs", 0, NULL);
    mount_fs("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    open_kmsg();
    init_log("[INIT] Kernel logging initialized (/dev/kmsg)");
    set_clock_from_rtc();

    mount_fstab_entries();

    ensure_dir("/run/user", 0755);
    ensure_dir("/run/user/0", 0700);

    ensure_dir("/var/log", 0755);
    open_init_log();
    if (persistlog_write_kmsg_snapshot(KERN_LOG_PATH, PERSIST_LOG_MAX_BYTES, PERSIST_LOG_KEEP) == 0) {
        init_log("[OK] Saved kernel log to %s", KERN_LOG_PATH);
    }

    ensure_symlink("/proc/self/fd", "/dev/fd");
    ensure_symlink("/proc/self/fd/0", "/dev/stdin");
    ensure_symlink("/proc/self/fd/1", "/dev/stdout");
    ensure_symlink("/proc/self/fd/2", "/dev/stderr");

    int zram_rc = zram_setup_swap("/sys/block/zram0", "/dev/zram0");
    if (zram_rc == 0) {
        init_log("[OK] Activated compressed RAM swap (/dev/zram0)");
    } else if (zram_rc < 0) {
        init_log("[ERR] Failed to activate zram swap: %s", strerror(errno));
    }

    int graphics_available = detect_graphics_available();
    if (graphics_available) {
        init_log("[INIT] Graphics available (/dev/dri/card0); starting compositor service on tty1");
    }

    configure_hostname();
    configure_environment(graphics_available);

    print_memory_summary();
    fflush(stdout);

    /*
     * PID 1 must never exit; supervise configured services forever.
     */
    supervise_services(graphics_available);
    return 0;
}
