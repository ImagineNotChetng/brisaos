# Robust Init (`PID 1`) and Service Supervision

This document describes how BrisaOS's `init` ([`init/init.c`](../init/init.c), [`init/service.h`](../init/service.h), [`init/service.c`](../init/service.c)) initializes the system, reaps orphan processes, logs to the kernel buffer, supervises services, manages multiple consoles, and executes a clean shutdown.

---

## Boot Initialization Sequence

When the Linux kernel executes `/init` as `PID 1`, it performs the following steps before starting services:

1. **Signal Setup (`setup_signals()`)**:
   * Ignores terminal/job-control signals (`SIGHUP`, `SIGPIPE`, `SIGQUIT`, `SIGTSTP`, `SIGTTIN`, `SIGTTOU`) in `PID 1`, restoring them to `SIG_DFL` in forked children before `execv()`.
   * Installs a `SIGCHLD` handler (`SA_NOCLDSTOP`) to wake the supervisor loop whenever any child exits.
   * Disables immediate hardware reset on `Ctrl+Alt+Del` via `reboot(RB_DISABLE_CAD)` so `Ctrl+Alt+Del` delivers `SIGINT` to `PID 1`.
   * Registers shutdown handlers:
     * `SIGTERM` / `SIGUSR1` → clean poweroff (`RB_POWER_OFF`)
     * `SIGUSR2` / `SIGINT` → clean reboot (`RB_AUTOBOOT`)
2. **Filesystems and `/dev` Symlinks**:
   * Mounts `/proc` (`proc`), `/sys` (`sysfs`), `/dev` (`devtmpfs`), `/dev/pts` (`devpts`), `/dev/shm` (`tmpfs`), `/tmp` (`tmpfs`), and `/run` (`tmpfs`).
   * Creates `/dev/fd`, `/dev/stdin`, `/dev/stdout`, and `/dev/stderr` pointing to `/proc/self/fd/*`.
3. **Kernel Ring Buffer Logging (`init_log()`)**:
   * Opens `/dev/kmsg` with `O_WRONLY | O_CLOEXEC` once `/dev` is mounted.
   * Every `[INIT]`, `[OK]`, and `[ERR]` line is printed to both `stdout` (the console) and `/dev/kmsg` (tagged `<7>` so it is recorded in `dmesg` without duplicating console output).
   * Right after, [`init/rtc.c`](../init/rtc.c) reads the hardware clock (`/dev/rtc0`, UTC) and sets the system clock (see [`docs/10`](10-devices.md#time-and-time-zones)).
   * Once filesystems are mounted, [`init/persistlog.c`](../init/persistlog.c) opens `/var/log/init.log` (appending `init_log()` lines) and saves a kernel ring buffer snapshot via `klogctl()` to `/var/log/kern.log` (skipped cleanly when `/` is read-only). Both files rotate up to 3 backups (`.1`–`.3`) when reaching 64 KiB, and `/var/log/init.log` is synced and closed before `/` remounts read-only on shutdown.
4. **Hostname, Environment, and zram Swap**:
   * Reads [`etc/hostname`](../etc/hostname) (`/etc/hostname` in the root filesystem, defaulting to `brisa`) and sets it with `sethostname()`.
   * Sets baseline environment variables inherited by all child processes: `PATH=/bin:/sbin:/usr/bin:/usr/sbin`, `HOME=/root`, `TERM=linux`, `SHELL=/bin/bash`, `LC_CTYPE=C.UTF-8` (UTF-8 input in the shell, see [`docs/06`](06-interactive-shell.md)), `XDG_RUNTIME_DIR=/run/user/0`, and (when graphics are available) `WAYLAND_DISPLAY=wayland-0`.
   * Configures `/dev/zram0` via [`init/zram.c`](../init/zram.c) (~50% of `MemTotal`, `SWAPSPACE2` header + `swapon()`) and disables it cleanly with `swapoff()` during shutdown.

---

## Orphan Reaping

`PID 1` blocks `SIGCHLD` outside `ppoll()` and calls `reap_children_supervisor()` whenever `SIGCHLD` arrives, looping `waitpid(-1, &status, WNOHANG)` until no exited children remain. Any exited process not owned by an active service is logged as a reaped orphan, preventing zombie (`Z`) entries in `/proc/*/stat`.

---

## Service Model and Supervisor

Per [ADR 0002](decisions/0002-service-model.md), services are defined as flat `key=value` files under `/etc/services.d/*.conf`:

```ini
# Interactive shell on serial console
exec=/bin/bash
tty=/dev/ttyS0
after=tty1 tty2 tty3
restart=always
```

Supported keys:

| Key | Required | Description |
| :--- | :--- | :--- |
| `name` | No | Service name (defaults to filename without `.conf`). |
| `exec` | Yes | Executable path and space-separated arguments. |
| `tty` | No | Terminal device path opened in a new session (`setsid()` + `TIOCSCTTY`) as `stdin`/`stdout`/`stderr`. |
| `restart` | No | `always` (default), `on-failure` (non-zero exit or signal), or `never`. |
| `after` | No | Space-separated service names started before this service. |
| `condition` | No | Boot-mode condition: `always` (default), `graphics` (only when DRM graphics are available), or `text` (only when graphics are unavailable or disabled with `nogfx`). |

### Supervision & Backoff

* Units are loaded in deterministic alphabetical order from `/etc/services.d`. If no valid units exist (such as minimal test images), `init` falls back to supervising `/bin/sh` on `/dev/console`.
* When a service starts, `init` writes its PID to `/run/<name>.pid` (removed on exit or stop).
* When a supervised service exits and its `restart` policy requires a restart:
  * If uptime was below `10s`, exponential backoff doubles from `1000ms` up to `30000ms` (`1s → 2s → 4s → 8s → 16s → 30s`).
  * If uptime reached at least `10s`, backoff resets to `1000ms`.
* The supervisor sleeps in `ppoll()` with zero CPU usage until either a signal arrives or the earliest `SVC_BACKOFF` timer expires.

---

## Multiple Consoles and Graphical Session

Before launching services, `init` checks whether DRM/KMS graphics are available (`/dev/dri/card0` is a character device, `/dev/tty1` is accessible, `/bin/compositor` is executable, and the kernel command line does not contain `nogfx`):

* **Graphics available (default in QEMU window mode):** `init` sets `WAYLAND_DISPLAY=wayland-0`, skips `tty1.conf` (`condition=text`), and starts `compositor.conf` (`condition=graphics`, `exec=/bin/compositor -R`, `tty=/dev/tty1`, `after=devd keymap`). The compositor takes `/dev/tty1` into `KD_GRAPHICS`/`K_OFF`/`VT_PROCESS` mode and handles `Ctrl+Alt+F1`..`F6` to suspend DRM master and `evdev` input when switching away.
* **Headless / text mode (serial boot or `nogfx` kernel flag):** `init` skips `compositor.conf` and starts `tty1.conf` (`/bin/bash` on `/dev/tty1`).
* **Text consoles always available:** `tty2.conf` (`/dev/tty2`), `tty3.conf` (`/dev/tty3`), and `ttyS0.conf` (`/dev/ttyS0`, used by `make run-serial` and `make test`) always run independent `/bin/bash` sessions. In graphical mode, press `Ctrl+Alt+F2` (or `Ctrl+Alt+F3`) to switch to a live text console, and `Alt+F1` (or `Ctrl+Alt+F1`) to return to the compositor.

Each console or graphical session runs in its own session (`setsid()`) with its own controlling terminal (`TIOCSCTTY`), so exiting or restarting one service does not affect the others.

`devd.conf` starts the device manager `/sbin/devd`, and the one-shot `keymap.conf` (`restart=never`) loads the console keyboard layout (see [`docs/10`](10-devices.md)).

---

## Clean Shutdown Sequence

The `poweroff` and `reboot` utilities ([`src/utils/poweroff.c`](../src/utils/poweroff.c), [`src/utils/reboot.c`](../src/utils/reboot.c)) send `SIGTERM` or `SIGUSR2` to `PID 1`. `init` then executes:

1. Sends `SIGTERM` to each running supervised service and removes `/run/<name>.pid`.
2. Sends `SIGTERM` to all remaining processes (`kill(-1, SIGTERM)`).
3. Waits up to `2000ms` (reaping exited processes as they terminate).
4. If any processes remain, sends `SIGKILL` (`kill(-1, SIGKILL)`) and waits up to `500ms`.
5. Calls `sync()`.
6. Reads `/proc/mounts` and unmounts filesystems in reverse order (falling back to `umount2(..., MNT_DETACH)` for busy mounts like `/dev` held by console descriptors, and remounting non-`rootfs` `/` read-only).
7. Calls `sync()`, closes `/dev/kmsg`, and invokes `reboot(RB_POWER_OFF)` or `reboot(RB_AUTOBOOT)`.

---

## Verification

`make test` verifies both host-side logic and live QEMU behavior:

* **Host unit tests (`make unit-test` / [`tests/test_init_logic.c`](../tests/test_init_logic.c))**: unit file parsing (including `condition=always|graphics|text`), invalid inputs, deterministic directory loading, argument splitting, dependency readiness, cycle detection, restart policies, and exponential backoff timing.
* **QEMU integration tests**: [`scripts/boot-test.sh`](../scripts/boot-test.sh), [`scripts/test-orphan-reap.sh`](../scripts/test-orphan-reap.sh), [`scripts/test-signals.sh`](../scripts/test-signals.sh), [`scripts/test-shutdown.sh`](../scripts/test-shutdown.sh), [`scripts/test-kmsg.sh`](../scripts/test-kmsg.sh), [`scripts/test-env.sh`](../scripts/test-env.sh), [`scripts/test-supervisor.sh`](../scripts/test-supervisor.sh), [`scripts/test-consoles.sh`](../scripts/test-consoles.sh), and [`scripts/test-compositor-service.sh`](../scripts/test-compositor-service.sh) (automatic boot into compositor on `tty1` with live `Ctrl+Alt+F2`/`Alt+F1` VT switching to `tty2`).
