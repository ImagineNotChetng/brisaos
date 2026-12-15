# ROADMAP

The path from today's minimal boot to **BrisaOS 1.0**, the first stable release.

## How to use this file

- Work is split into **phases**. Each phase ends in a **milestone version** (`v0.x`) that must boot and pass its checks before the next phase starts.
- Every task has an ID (e.g. `3.4`) and a **Done when** line. The line is the success criterion: a task is not finished until it is verifiably met (see the principles in [`AGENTS.md`](AGENTS.md)).
- Tasks marked **[DECISION]** need a choice before work starts. Record the choice in `docs/decisions/NNNN-title.md` (see task 1.6) and ask the project owner when it is not obvious.
- Mark a task done with `[x]` in the same commit that completes it. Add, split, or reorder tasks when reality changes; this file is a plan, not a contract.
- Order inside a phase is a suggestion. Order between phases matters: later phases depend on earlier ones.

## What "1.0 stable" means

BrisaOS 1.0 is released when all of the following are true:

1. It installs from an ISO onto a real x86_64 UEFI PC and onto a QEMU VM.
2. It boots to a graphical login, then to a Windows 11-style desktop (taskbar, Start menu, windows that move, resize, snap, minimize and maximize).
3. The core apps work: file explorer, terminal, settings, text editor, task manager, image viewer.
4. Networking (wired, and Wi-Fi on supported hardware), audio, USB storage, and keyboard/mouse/touchpad work.
5. The system updates itself safely and can roll back a bad update.
6. Idle resource use meets the performance budget (task 16.2).
7. The automated test suite passes in CI, and no known bug causes data loss or a crash of the desktop session.
8. Every component is documented in `docs/`.

## Milestone overview

| Version | Phase | Result |
| :--- | :--- | :--- |
| `v0.1` | 0. Foundations | Kernel + own PID 1 + built-in shell boot in QEMU ✅ |
| `v0.2` | 1. Developer & agent infrastructure | One-command build, automated boot test, CI ✅ |
| `v0.3` | 2. Robust init | PID 1 that reaps, supervises, logs and shuts down cleanly ✅ |
| `v0.4` | 3. Shell & core utilities | Shell that runs programs, pipes and redirects; basic utilities ✅ |
| `v0.5` | 4. Persistent storage & root filesystem | Boots from a disk with a real ext4 root ✅ |
| `v0.6` | 5. Devices & hardware | Hotplug, kernel modules, time, consoles ✅ |
| `v0.7` | 6. Networking | DHCP, DNS, working internet in the VM ✅ |
| `v0.8` | 7. Graphics foundation | Pixels, fonts, images, mouse cursor on screen via DRM/KMS ✅ |
| `v0.9` | 8. Compositor & window system | Multiple client windows composited and usable ✅ |
| `v0.10` | 9. UI toolkit | C++ widget toolkit with the Windows 11 look ✅ |
| `v0.11` | 10. Desktop shell | Taskbar, Start menu, notifications, login ✅ |
| `v0.12` | 11. Core applications | Explorer, terminal, settings, editor, task manager, viewer |
| `v0.13` | 12. System services | Users, power, audio, clipboard, configuration |
| `v0.14` | 13. Security | Permissions, sandboxing basics, signed updates |
| `v0.15` | 14. Packaging, updates & installation | Packages, updates with rollback, bootloader, ISO installer |
| `v0.16` | 15. Real hardware | Runs on a defined set of real PCs |
| `v1.0-rc` → `v1.0` | 16. Stabilization & release | Performance budget met, bugs fixed, released |

---

## Phase 0: Foundations → `v0.1` ✅

- [x] **0.1** Linux 6.18 kernel config for x86_64 QEMU (`kernel/minimal.config`, [`docs/02`](docs/02-kernel-build.md)).
- [x] **0.2** Static PID 1 in C (`init/init.c`, [`docs/03`](docs/03-init-pid1.md)).
- [x] **0.3** initramfs packaging and QEMU launch scripts ([`docs/04`](docs/04-initramfs-and-qemu.md)).
- [x] **0.4** Mount `/proc`, `/sys`, `/dev` and print a RAM summary ([`docs/05`](docs/05-virtual-filesystems.md)).
- [x] **0.5** Built-in shell as `/bin/sh` with `help`, `clear`, `mem`, `uptime`, `ls`, `cat`, `reboot`, `poweroff`, `exit`; respawned by init ([`docs/06`](docs/06-interactive-shell.md)).
- [x] **0.6** `.gitattributes` (LF for `*.sh`) and `AGENTS.md`.

---

## Phase 1: Developer & agent infrastructure → `v0.2` ✅

Goal: anyone, human or AI agent, can build, boot and verify the system with one command and no screen.

- [x] **1.1** `Makefile` at the root with `make` (build initramfs), `make run` (QEMU with window), `make clean`.
  *Done when:* `make clean && make` produces `build/initramfs.cpio.gz` from a fresh clone.
- [x] **1.2** Serial console: add `console=ttyS0` to the kernel command line and a `make run-serial` target (`-nographic`).
  *Done when:* boot messages and the `brisa>` prompt appear in the terminal without a QEMU window.
- [x] **1.3** Make KVM optional in `run-qemu.sh` (use it only when `/dev/kvm` is accessible).
  *Done when:* the VM boots both with and without KVM.
- [x] **1.4** Automated boot test (`make test`): boot headless, send `help`, `mem`, `ls /proc`, `poweroff` over serial, check expected output, fail on timeout or kernel panic.
  *Done when:* `make test` exits 0 on a good build and non-zero when the shell is broken on purpose.
- [x] **1.5** Reproducible kernel build script (`scripts/build-kernel.sh`): download a pinned kernel version, verify its checksum, apply `kernel/minimal.config`, build `build/bzImage`.
  *Done when:* the script builds `bzImage` on a clean Ubuntu/WSL and `make test` passes with it.
- [x] **1.6** Architecture Decision Records: create `docs/decisions/` with a template and `0001-use-linux-kernel.md`.
  *Done when:* the template exists and `AGENTS.md` tells agents to record decisions there.
- [x] **1.7** GitHub Actions CI: build the kernel (cached), build the initramfs, run `make test` on every push and pull request.
  *Done when:* a green check appears on `main` and a deliberately broken branch shows red.
- [x] **1.8** Compiler hardening: build with `-Wall -Wextra -Werror` and add a static analysis step to CI (done with GCC's built-in `-fanalyzer` via `make check`, so no extra tool is needed).
  *Done when:* CI fails on any new warning.
- [x] **1.9** Update `AGENTS.md` so the verification step says "run `make test`", and list the `make` targets.
  *Done when:* an agent can follow `AGENTS.md` alone to build and test.

---

## Phase 2: Robust init → `v0.3` ✅

Goal: a PID 1 that is correct as the parent of every process and can manage services.

- [x] **2.1** Reap all children: handle `SIGCHLD` and call `waitpid(-1, ..., WNOHANG)` in a loop so orphans never become zombies.
  *Done when:* a test program that leaves orphans produces no `Z` state entries in `/proc/*/stat`.
- [x] **2.2** Signal handling for PID 1: ignore or handle signals deliberately; `SIGTERM`/`SIGUSR1`/`SIGUSR2` trigger reboot/poweroff paths; `Ctrl+Alt+Del` (`SIGINT` via `reboot(RB_DISABLE_CAD)`) handled.
  *Done when:* each signal produces the documented action in the boot test.
- [x] **2.3** Clean shutdown sequence: send `SIGTERM` to all processes, wait, `SIGKILL` the rest, `sync`, unmount filesystems (reverse order), then `reboot()`. Move `reboot`/`poweroff` from the shell to ask init to do this.
  *Done when:* poweroff after writing to a disk (Phase 4) loses no data and filesystems are unmounted cleanly.
- [x] **2.4** Extra mounts: `devpts` on `/dev/pts`, `tmpfs` on `/tmp`, `/run`, `/dev/shm`; create `/dev/stdin|stdout|stderr` symlinks.
  *Done when:* the mounts appear in `/proc/mounts` at every boot.
- [x] **2.5** Logging: init writes its messages to `/dev/kmsg` (visible in `dmesg`) as well as the console.
  *Done when:* `[INIT]` messages appear in the kernel log.
- [x] **2.6** Hostname and basic environment: set hostname from `/etc/hostname`; set `PATH`, `HOME`, `TERM` for children.
  *Done when:* `/proc/sys/kernel/hostname` matches the file.
- [x] **2.7** **[DECISION]** Service model: how services are described (simple text unit files in `/etc/services.d/`?), dependencies, restart policy.
  *Done when:* decision recorded in `docs/decisions/`.
- [x] **2.8** Service supervisor: start services from their definitions, restart on crash with backoff, stop them on shutdown. The shell becomes one service (`getty`-like on `tty1` and `ttyS0`).
  *Done when:* killing a supervised service restarts it; the boot test covers it.
- [x] **2.9** Multiple consoles: a login shell on `tty1`–`tty3` (switch with `Alt+F1..F3`) and on `ttyS0`.
  *Done when:* each console has an independent shell.
- [x] **2.10** Unit tests for init logic that does not need PID 1 (parsing service files, backoff timing).
  *Done when:* `make test` also runs these tests.
- [x] **2.11** Document the new init in `docs/07-init-services.md`.

---

## Phase 3: Shell & core utilities → `v0.4` ✅

Goal: a usable command line that runs real programs.

- [x] **3.1** **[DECISION]** C library: keep glibc static, or switch to musl (smaller static binaries). Recommendation to evaluate: musl.
  *Done when:* decision recorded; build uses the chosen libc.
- [x] **3.2** **[DECISION]** Utilities: write our own, or ship an existing set (e.g. BusyBox/toybox) as a temporary base and replace parts over time.
  *Done when:* decision recorded.
- [x] **3.3** Argument parsing: full tokenizer with quotes (`'`, `"`) and backslash escapes; unlimited arguments.
  *Done when:* unit tests cover quoting edge cases.
- [x] **3.4** Run external programs: `fork` + `execve` with `PATH` lookup; report exit status (`$?`).
  *Done when:* `/bin/echo hi` and `echo hi` (via `PATH`) both work.
- [x] **3.5** Environment variables: `export`, `unset`, `env`, `$VAR` expansion.
- [x] **3.6** Pipes (`|`) and redirection (`>`, `>>`, `<`, `2>`).
  *Done when:* `cat /proc/meminfo | grep Mem > /tmp/m` works and the boot test checks it.
- [x] **3.7** Built-ins: `cd`, `pwd`, `exit [code]`, `history`; sequencing with `;`, `&&`, `||`.
- [x] **3.8** Job control basics: `Ctrl+C` interrupts the foreground program without killing the shell; background jobs with `&`.
- [x] **3.9** Line editing: arrow keys, history navigation, `Tab` completion of commands and paths.
- [x] **3.10** Script execution: run a file of commands (`sh script.sh`) and `#!` scripts.
- [x] **3.11** Core utilities (own or chosen per 3.2): `ls`, `cat`, `echo`, `mkdir`, `rmdir`, `rm`, `cp`, `mv`, `touch`, `ln`, `chmod`, `head`, `tail`, `grep`, `wc`, `ps`, `kill`, `free`, `df`, `du`, `mount`, `umount`, `dmesg`, `uname`, `date`, `sleep`, `clear`.
  *Done when:* each has a test in the boot test or unit tests.
- [x] **3.12** Move `mem`, `uptime` etc. out of the shell into standalone programs (`free`, `uptime`).
- [x] **3.13** Document the shell and utilities (`docs/06` updated, `docs/08-core-utilities.md`).

Note: the own shell from this phase was later replaced by GNU bash ([ADR 0019](docs/decisions/0019-system-shell.md)).

---

## Phase 4: Persistent storage & root filesystem → `v0.5` ✅

Goal: the system lives on a disk, not only in RAM.

- [x] **4.1** **[DECISION]** Filesystem hierarchy: standard FHS (`/bin`, `/etc`, `/usr`, `/home`...) or a custom layout (e.g. Windows-like `/System`, `/Users`) with compatibility links.
  *Done when:* decision recorded and documented in `docs/09-filesystem-layout.md`.
- [x] **4.2** Disk image tooling: `make disk` creates a GPT disk image with an EFI partition and an ext4 root partition, populated from `rootfs/`.
- [x] **4.3** Boot from disk: initramfs finds the root partition (by UUID/label from the kernel command line), mounts it and `switch_root`s into it.
  *Done when:* after boot, `/` is the ext4 partition (check `/proc/mounts`).
- [x] **4.4** Filesystem check at boot (`fsck` before mounting read-write) and read-only fallback on errors.
- [x] **4.5** `/etc/fstab` (or equivalent) for additional mounts.
- [x] **4.6** Persistent logs: kernel and init logs saved to `/var/log` across reboots, with rotation.
- [x] **4.7** Swap or zram (decide; zram fits the low-RAM goal).
- [x] **4.8** Boot test runs against the disk image too.
  *Done when:* a file written before `poweroff` exists after the next boot.

---

## Phase 5: Devices & hardware → `v0.6` ✅

- [x] **5.1** Device manager daemon: listen to kernel uevents (netlink), create/remove `/dev` nodes and symlinks, set permissions.
  *Done when:* hot-adding a virtual USB disk in QEMU creates its device node.
- [x] **5.2** Kernel module loading: build drivers as modules where sensible, autoload by `modalias` on uevent.
- [x] **5.3** Input device discovery: list keyboards, mice and touchpads under `/dev/input` with their capabilities.
- [x] **5.4** Time: read RTC at boot, set system clock, time zones (`/etc/localtime`), `date` shows local time.
- [x] **5.5** Keyboard layouts on the text console (at least US and Spanish/Latin American).
- [x] **5.6** USB storage: automount removable drives under a known path.
- [x] **5.7** Trim `kernel/minimal.config`: remove unused drivers, measure boot time and `bzImage` size before/after.
  *Done when:* size and boot-time numbers are recorded in `docs/02`.
- [x] **5.8** Document devices in `docs/10-devices.md`.

---

## Phase 6: Networking → `v0.7` ✅

- [x] **6.1** Bring up loopback and `virtio-net` interfaces with a small `ip`-like tool (netlink).
- [x] **6.2** DHCP client service (own or chosen; record decision).
  *Done when:* the VM gets an address from QEMU's user-mode network.
- [x] **6.3** DNS: `/etc/resolv.conf` from DHCP; resolution works with the chosen libc.
- [x] **6.4** Network tools: `ping`, a simple HTTP fetch tool (`fetch`/`curl`-like).
  *Done when:* the boot test downloads a known small file.
- [x] **6.5** **[DECISION]** TLS library for HTTPS (needed later for updates).
- [x] **6.6** Network manager service: tracks interfaces and state, exposes it to the desktop later (Wi-Fi in Phase 15).
- [x] **6.7** Basic firewall defaults (nftables rules: allow outgoing, block unsolicited incoming).
- [x] **6.8** Document networking in `docs/11-networking.md`.

---

## Phase 7: Graphics foundation → `v0.8` ✅

Goal: draw anything on screen directly through the kernel, no X11.

- [x] **7.1** DRM/KMS test program (C): open `/dev/dri/card0`, pick connector/CRTC/mode, allocate a dumb buffer, fill it with a color.
  *Done when:* the QEMU window shows a solid color full-screen.
- [x] **7.2** Double buffering with page flips synced to vblank (no tearing).
- [x] **7.3** Mode handling: list modes, choose native resolution, handle resolution changes.
- [x] **7.4** 2D drawing library (C++): rectangles, rounded rectangles, lines, alpha blending, clipping.
  *Done when:* unit tests compare rendered buffers to reference images.
- [x] **7.5** **[DECISION]** Font rendering: FreeType + HarfBuzz, or a smaller alternative. Pick a default UI font with a license that allows redistribution (e.g. Inter, Noto, Segoe-like alternatives).
- [x] **7.6** Text rendering: UTF-8 text with antialiasing, kerning, line layout.
- [x] **7.7** Image loading: PNG and JPEG (wallpapers, icons); SVG for icons (decide library).
- [x] **7.8** Input from evdev: keyboard events with layout mapping (decide: libxkbcommon or own), mouse/touchpad motion and buttons.
- [x] **7.9** Software mouse cursor, then hardware cursor plane when available.
- [x] **7.10** **[DECISION]** GPU acceleration: Mesa (EGL + OpenGL ES / Vulkan) on `virtio-gpu` and real GPUs, keeping the software renderer as fallback. See [ADR 0012](docs/decisions/0012-gpu-acceleration.md).
- [x] **7.11** Demo program: a window-like rectangle with text that follows the mouse at the display's refresh rate.
  *Done when:* it runs smoothly in QEMU and a screenshot test is captured headless (QEMU `screendump`).
- [x] **7.12** Screenshot-based test harness: capture the screen in CI and compare to reference images with a tolerance.
- [x] **7.13** Document graphics in `docs/12-graphics.md`.

---

## Phase 8: Compositor & window system → `v0.9` ✅

- [x] **8.1** **[DECISION]** Client protocol: implement Wayland (compatible with existing apps and toolkits such as GTK, Qt, Firefox, Wine) or a custom protocol. Recommendation to evaluate: Wayland, because it lets existing Linux apps run. See [ADR 0013](docs/decisions/0013-client-protocol.md).
  *Done when:* decision recorded with trade-offs.
- [x] **8.2** Compositor core (C++): owns DRM/KMS and input, accepts client connections over a Unix socket.
- [x] **8.3** Shared-memory buffers from clients; later GPU buffers (dmabuf).
- [x] **8.4** Composition: draw windows in stacking order with alpha; damage tracking so only changed regions are redrawn.
  *Done when:* an idle desktop uses ~0% CPU (measure with `top`).
- [x] **8.5** Input routing: pointer focus, keyboard focus, click-to-focus, key repeat.
- [x] **8.6** Window management: move, resize, minimize, maximize, close, z-order; server-side or client-side decorations (decide). See [ADR 0014](docs/decisions/0014-window-decorations.md).
- [x] **8.7** Multiple monitors: arrangement, per-monitor resolution and refresh rate.
- [x] **8.8** HiDPI: per-monitor scale factors (100%, 125%, 150%, 200%).
- [x] **8.9** Popups, menus and tooltips positioned correctly.
- [x] **8.10** Crash safety: a crashing client never takes down the compositor; the compositor restarts on crash and the session survives where possible.
- [x] **8.11** Run a third-party client (e.g. a terminal or a demo from an existing toolkit) if Wayland was chosen. See [ADR 0015](docs/decisions/0015-third-party-wayland-client.md).
- [x] **8.12** Init starts the compositor as a service instead of the text shell when graphics are available; text console stays available on `tty2`.
- [x] **8.13** Document the compositor in `docs/13-compositor.md`.
- [x] **8.14** GPU composition backend ([ADR 0012](docs/decisions/0012-gpu-acceleration.md)): Mesa with EGL + OpenGL ES 2/3 on GBM (`virgl`, `iris`, `radeonsi`) behind the compositor's output interface; `gfx::Canvas` stays the fallback without a GPU driver. Write a follow-up decision record for the build (dynamic linking, LLVM, CI testing) before starting.
  *Done when:* the compositor runs GPU-composited on `virtio-gpu-gl` in QEMU, falls back to software on plain `virtio-gpu`, and both produce matching screenshots within tolerance.

---

## Phase 9: UI toolkit → `v0.10` ✅

Goal: one C++ toolkit that all native apps and the desktop use, with the Windows 11 look.

- [x] **9.1** **[DECISION]** Build our own toolkit or base it on an existing one. Record decision. See [ADR 0017](docs/decisions/0017-ui-toolkit.md).
- [x] **9.2** Event loop, timers, and client connection to the compositor.
- [x] **9.3** Layout system: rows, columns, grids, padding, alignment, scrolling.
- [x] **9.4** Basic widgets: label, button, text box, checkbox, radio, toggle switch, slider, combo box, list, tree, tabs, progress bar, scroll bar, menu, context menu, dialog.
- [x] **9.5** Text input: selection, copy/paste, undo, IME-ready design, Unicode.
- [x] **9.6** Theme engine with Windows 11-inspired design tokens: rounded corners, Mica/Acrylic-like translucency, light and dark modes, accent color, a Fluent-like icon set with redistributable licensing (original icons, not copied from Windows).
- [x] **9.7** Animations: easing curves, transitions for open/close/minimize.
- [x] **9.8** Accessibility basics: keyboard navigation everywhere, focus indicators, high contrast mode, text scaling.
- [x] **9.9** Localization: translatable strings; ship English and Spanish.
- [x] **9.10** Widget gallery app to view every widget in both themes; used for screenshot tests.
- [x] **9.11** Document the toolkit API in `docs/14-ui-toolkit.md`.

---

## Phase 10: Desktop shell → `v0.11` ✅

- [x] **10.1** Desktop and wallpaper; desktop icons optional.
- [x] **10.2** Taskbar: centered app icons, running indicators, pinning, clock and date, system tray area.
- [x] **10.3** Start menu: pinned apps, all apps list, search, power options (sleep, restart, shut down).
- [x] **10.4** App launcher registry: apps declared with a small descriptor file (name, icon, command, file types).
- [x] **10.5** Alt+Tab switcher and Win key shortcuts (`Win` opens Start, `Win+E` explorer, `Win+D` desktop, `Win+L` lock).
- [x] **10.6** Window snapping: drag to edges/corners; snap layouts on hover over maximize.
- [x] **10.7** Notifications: popups and a notification center.
- [x] **10.8** Quick settings panel: volume, brightness, network, battery, dark mode.
- [x] **10.9** Login screen and lock screen (depends on 12.1).
- [x] **10.10** Virtual desktops ([ADR 0018](docs/decisions/0018-virtual-desktops.md): `ext-workspace-v1`, Task View `Win+Tab`, `Win+Ctrl+Left/Right/D/F4`).
- [x] **10.11** Document the desktop shell in `docs/15-desktop-shell.md`.

---

## Phase 11: Core applications → `v0.12`

Each app: uses the toolkit, supports light/dark, keyboard accessible, has screenshot tests.

- [x] **11.1** Terminal emulator (VT100/xterm escape sequences, tabs, copy/paste, scrollback).
- [x] **11.2** File explorer: navigation pane, breadcrumbs, icons/list views, copy/move/delete with progress, trash, file associations, open removable drives.
- [x] **11.3** Settings: display, network, personalization (wallpaper, theme, accent), date/time, language/keyboard, input/devices, apps & notifications, accessibility, lock screen, about (audio, ACPI power, accounts, updates, Wi-Fi/Bluetooth gated for Phases 12–15). See [`docs/16-apps.md`](docs/16-apps.md).
- [x] **11.4** Text editor (Notepad-like): open/save, UTF-8, find/replace, undo. See [`docs/16-apps.md`](docs/16-apps.md).
- [ ] **11.5** Task manager: processes with CPU/RAM, end task, startup services, performance graphs.
- [ ] **11.6** Image viewer: open PNG/JPEG/SVG, zoom, next/previous.
- [ ] **11.7** Web browser: **[DECISION]** ship an existing browser (e.g. Firefox) rather than writing one; requires Wayland support from Phase 8.
- [ ] **11.8** Document each app in `docs/16-apps.md`.

---

## Phase 12: System services → `v0.13`

- [ ] **12.1** Users and login: user accounts, password hashing, home directories, a session manager that starts the desktop for the logged-in user.
- [ ] **12.2** IPC bus for apps and services (decide: D-Bus for compatibility, or own).
- [ ] **12.3** Configuration storage: per-user and system settings in a documented format with change notifications.
- [ ] **12.4** Audio: **[DECISION]** PipeWire or own server on top of ALSA; volume control, default device selection.
- [ ] **12.5** Power management: ACPI power button, lid, battery status, sleep (suspend-to-RAM), screen blanking, CPU frequency policy.
- [ ] **12.6** Clipboard and drag-and-drop between apps.
- [ ] **12.7** Notifications daemon used by apps and the desktop.
- [ ] **12.8** Display brightness control (laptops).
- [ ] **12.9** Crash reporting: collect core dumps/logs of crashed apps for debugging.
- [ ] **12.10** Document services in `docs/17-system-services.md`.

---

## Phase 13: Security → `v0.14`

- [ ] **13.1** Privilege separation: desktop and apps run as the user, never as root; only init and selected services run privileged.
- [ ] **13.2** Admin elevation prompt (UAC-like) for system changes.
- [ ] **13.3** File permissions and secure defaults for `/etc`, home directories, device nodes.
- [ ] **13.4** Kernel hardening options and boot parameters reviewed (`docs/decisions/`).
- [ ] **13.5** App sandboxing basics (namespaces/seccomp) for untrusted apps (scope decided before work).
- [ ] **13.6** Disk encryption option at install time (LUKS) (decide if in 1.0).
- [ ] **13.7** Security review of every service that parses external input (network, files, USB).
- [ ] **13.8** Document the security model in `docs/18-security.md`.

---

## Phase 14: Packaging, updates & installation → `v0.15`

- [ ] **14.1** **[DECISION]** Update model: classic packages, or image-based system with A/B partitions (simpler rollback, fits a curated OS).
- [ ] **14.2** Build system produces the full system image reproducibly from source.
- [ ] **14.3** Signed updates: sign with a project key, verify before applying.
- [ ] **14.4** Update service: download over HTTPS, apply in the background, switch on reboot, automatic rollback if the new version fails to boot.
  *Done when:* a deliberately broken update rolls back automatically in a VM test.
- [ ] **14.5** **[DECISION]** Bootloader for UEFI (e.g. systemd-boot or Limine), with boot entries for A/B and recovery.
- [ ] **14.6** Live ISO: boots from USB/ISO into the desktop without installing.
- [ ] **14.7** Graphical installer: disk selection, partitioning (wipe disk; dual-boot optional), user creation, language, time zone.
- [ ] **14.8** Recovery mode: text shell to repair a broken system.
- [ ] **14.9** Way to install additional apps (e.g. Flatpak support or own app store; decide).
- [ ] **14.10** Release pipeline in CI: build ISO, run the full test suite in a VM, publish artifacts and checksums.
- [ ] **14.11** Document installation and updates in `docs/19-install-and-update.md`.

---

## Phase 15: Real hardware → `v0.16`

- [ ] **15.1** Define the supported hardware list for 1.0 (e.g. 2–4 specific PCs/laptops plus QEMU/VirtualBox/VMware).
- [ ] **15.2** Real GPU support via kernel drivers + Mesa (Intel, AMD; NVIDIA via nouveau or proprietary driver: decide).
- [ ] **15.3** Wi-Fi: firmware loading, WPA2/WPA3 (e.g. iwd), network picker in quick settings.
- [ ] **15.4** Bluetooth (decide if in 1.0).
- [ ] **15.5** Laptops: touchpad gestures, battery, brightness keys, suspend/resume reliability.
- [ ] **15.6** Audio on real hardware (Intel HDA, USB audio).
- [ ] **15.7** Hardware test checklist run on each supported machine, results stored in `docs/hardware/`.

---

## Phase 16: Stabilization & release → `v1.0`

- [ ] **16.1** Feature freeze: only bug fixes after `v1.0-rc1`.
- [ ] **16.2** Performance budget defined and met. Proposed starting targets, to be confirmed: idle desktop RAM and CPU, boot-to-desktop time, ISO size. Measure each in CI.
- [ ] **16.3** Long-running stability test: desktop session running 24 h with automated activity, no leaks or crashes.
- [ ] **16.4** Test coverage review: every component has unit, boot, or screenshot tests.
- [ ] **16.5** Bug triage: zero open data-loss, security, or session-crash bugs.
- [ ] **16.6** Documentation complete: user guide (install, use, update) and developer docs in `docs/`.
- [ ] **16.7** Legal: license for the project chosen and in `LICENSE`; third-party licenses listed; no Microsoft-owned assets (fonts, icons, wallpapers, names) included.
- [ ] **16.8** Release candidates (`v1.0-rc1`, `rc2`...) published and tested on all supported hardware.
- [ ] **16.9** Release `v1.0`: tag, signed ISO and checksums, release notes, website/README updated.

---

## After 1.0

Not required for 1.0; considered afterwards.

- Windows app compatibility: integrate Wine (the kernel already enables `CONFIG_NTSYNC`), launch `.exe` from the explorer, file associations, per-app prefixes.
- Gaming support: Vulkan, controller support, Proton-style tooling.
- More languages and keyboard layouts.
- ARM64 support.
- Accessibility: screen reader, on-screen keyboard.
- Touch and tablet mode.
