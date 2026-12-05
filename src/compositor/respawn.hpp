#ifndef WINLINUX_COMPOSITOR_RESPAWN_HPP
#define WINLINUX_COMPOSITOR_RESPAWN_HPP

namespace comp {

/* Runs one compositor instance serving the inherited listening socket; returns its exit code. */
using InstanceMain = int (*)(int listen_fd, void *arg);

/* Restart delays after a crash: 100 ms doubling to 1600 ms, giving up after 5 quick crashes. */
constexpr int RESPAWN_BASE_DELAY_MS = 100;
constexpr int RESPAWN_MAX_QUICK_CRASHES = 5;
constexpr int RESPAWN_STABLE_UPTIME_MS = 10000;

/*
 * Crash-restart keeper. Binds $XDG_RUNTIME_DIR/<socket_name> (with the libwayland .lock file)
 * once, then runs instance(listen_fd, arg) in a forked child. If the child dies from a signal it
 * is restarted with backoff while the socket stays open, so clients that connect during the
 * restart are queued instead of refused. A normal exit ends the keeper with the child's exit
 * code; SIGTERM/SIGINT are forwarded to the child. Returns 1 when the socket cannot be set up or
 * after RESPAWN_MAX_QUICK_CRASHES consecutive crashes that each ran under 10 s.
 */
int run_respawning(const char *socket_name, InstanceMain instance, void *arg);

} // namespace comp

#endif
