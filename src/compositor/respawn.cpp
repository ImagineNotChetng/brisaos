#include "respawn.hpp"

#include "compositor.hpp"
#include "vt.hpp"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace comp {
namespace {

struct KeeperSocket {
    int fd = -1;
    int lock_fd = -1;
    bool locked = false;
    char path[sizeof(sockaddr_un::sun_path)] = {};
    char lock_path[sizeof(sockaddr_un::sun_path) + 8] = {};
};

/* Creates, locks and binds the listening socket the way wl_display_add_socket() does. */
bool open_keeper_socket(const char *name, KeeperSocket *ks) {
    char dir[sizeof(ks->path)];
    if (!ensure_runtime_dir(dir, sizeof(dir))) {
        printf("[ERR] compositor: failed to prepare XDG_RUNTIME_DIR: %s\n", strerror(errno));
        return false;
    }
    int n = snprintf(ks->path, sizeof(ks->path), "%s/%s", dir, name);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(ks->path)) {
        printf("[ERR] compositor: socket path too long: %s/%s\n", dir, name);
        return false;
    }
    snprintf(ks->lock_path, sizeof(ks->lock_path), "%s.lock", ks->path);

    ks->lock_fd = open(ks->lock_path, O_CREAT | O_CLOEXEC | O_RDWR, 0660);
    if (ks->lock_fd < 0 || flock(ks->lock_fd, LOCK_EX | LOCK_NB) < 0) {
        printf("[ERR] compositor: cannot lock %s (another compositor running?): %s\n",
               ks->lock_path, strerror(errno));
        return false;
    }
    ks->locked = true;
    if (unlink(ks->path) < 0 && errno != ENOENT) { /* stale socket of a dead compositor */
        printf("[ERR] compositor: cannot remove stale %s: %s\n", ks->path, strerror(errno));
        return false;
    }

    ks->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path, ks->path, sizeof(addr.sun_path));
    if (ks->fd < 0 || bind(ks->fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0 ||
        listen(ks->fd, 128) < 0) {
        printf("[ERR] compositor: cannot listen on %s: %s\n", ks->path, strerror(errno));
        return false;
    }
    return true;
}

void close_keeper_socket(KeeperSocket *ks) {
    if (ks->fd >= 0) {
        close(ks->fd);
    }
    if (ks->locked) {
        unlink(ks->path);
        unlink(ks->lock_path);
    }
    if (ks->lock_fd >= 0) {
        close(ks->lock_fd);
    }
}

long long monotonic_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000LL;
}

/* Waits for child pid to exit, forwarding SIGTERM/SIGINT to it (and setting *stopping). */
void wait_instance(pid_t pid, const sigset_t *mask, bool *stopping, int *status) {
    for (;;) {
        int sig = sigwaitinfo(mask, nullptr);
        if (sig == SIGTERM || sig == SIGINT) {
            *stopping = true;
            kill(pid, sig);
            continue;
        }
        if (sig < 0 && errno != EINTR) {
            /* Cannot wait for signals: fall back to a plain blocking wait. */
            while (waitpid(pid, status, 0) < 0 && errno == EINTR) {
            }
            return;
        }
        if (waitpid(pid, status, WNOHANG) == pid) {
            return;
        }
    }
}

/* Sleeps delay_ms; returns true if SIGTERM/SIGINT arrived meanwhile. */
bool sleep_unless_stopped(int delay_ms, const sigset_t *mask) {
    long long deadline = monotonic_ms() + delay_ms;
    for (long long left = delay_ms; left > 0; left = deadline - monotonic_ms()) {
        struct timespec ts{};
        ts.tv_sec = static_cast<time_t>(left / 1000);
        ts.tv_nsec = static_cast<long>((left % 1000) * 1000000LL);
        int sig = sigtimedwait(mask, nullptr, &ts);
        if (sig == SIGTERM || sig == SIGINT) {
            return true;
        }
    }
    return false;
}

} // namespace

int run_respawning(const char *socket_name, InstanceMain instance, void *arg) {
    const char *name = (socket_name && socket_name[0]) ? socket_name : "wayland-0";
    KeeperSocket ks;
    if (!open_keeper_socket(name, &ks)) {
        close_keeper_socket(&ks);
        return 1;
    }

    sigset_t mask;
    sigset_t old_mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGINT);
    sigprocmask(SIG_BLOCK, &mask, &old_mask);

    printf("[OK] compositor: keeper pid=%d holding %s across instance crashes\n",
           static_cast<int>(getpid()), ks.path);

    int rc = 1;
    int quick_crashes = 0;
    for (;;) {
        fflush(stdout);
        long long started = monotonic_ms();
        pid_t pid = fork();
        if (pid < 0) {
            printf("[ERR] compositor: fork failed: %s\n", strerror(errno));
            break;
        }
        if (pid == 0) {
            sigprocmask(SIG_SETMASK, &old_mask, nullptr);
            prctl(PR_SET_PDEATHSIG, SIGTERM); /* never outlive the keeper */
            close(ks.lock_fd);
            int code = instance(ks.fd, arg);
            fflush(nullptr);
            _exit(code);
        }

        bool stopping = false;
        int status = 0;
        wait_instance(pid, &mask, &stopping, &status);
        if (stopping || !WIFSIGNALED(status)) {
            rc = WIFEXITED(status) ? WEXITSTATUS(status) : 0;
            break;
        }
        /* Restore VT text/keyboard mode if the crashed child left tty1 in KD_GRAPHICS/K_OFF. */
        vt_restore_terminal(STDIN_FILENO);

        if (monotonic_ms() - started >= RESPAWN_STABLE_UPTIME_MS) {
            quick_crashes = 0;
        }
        quick_crashes++;
        int sig = WTERMSIG(status);
        if (quick_crashes >= RESPAWN_MAX_QUICK_CRASHES) {
            printf("[ERR] compositor: instance pid=%d crashed (signal %d: %s); %d crashes in a "
                   "row, giving up\n",
                   static_cast<int>(pid), sig, strsignal(sig), quick_crashes);
            rc = 1;
            break;
        }
        int delay_ms = RESPAWN_BASE_DELAY_MS << (quick_crashes - 1);
        printf("[ERR] compositor: instance pid=%d crashed (signal %d: %s); restarting in %d ms\n",
               static_cast<int>(pid), sig, strsignal(sig), delay_ms);
        fflush(stdout);
        if (sleep_unless_stopped(delay_ms, &mask)) {
            rc = 0;
            break;
        }
    }

    sigprocmask(SIG_SETMASK, &old_mask, nullptr);
    close_keeper_socket(&ks);
    fflush(stdout);
    return rc;
}

} // namespace comp
