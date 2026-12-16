# Initial RAM Filesystem (`initramfs`) and QEMU Booting

This document explains how our compiled `/init` binary is packaged alongside the Linux kernel and booted inside QEMU.

## What is `initramfs`?

Before an operating system mounts a real hard drive or SSD partition, the Linux kernel needs a tiny root filesystem in RAM so it can locate and run `/init`.

An **`initramfs`** (Initial RAM Filesystem) is a compressed `cpio` archive (`newc` format) loaded into memory by the bootloader (or directly by QEMU via `-initrd`). The kernel unpacks it into an in-memory filesystem (`tmpfs`/`rootfs`) and then executes `/init` as `PID 1`.

---

## Packaging Script ([`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh))

Our packaging script performs three steps:

1. **Compiles `init/init.c` statically** into `build/init`.
2. **Creates a clean staging directory** (`/tmp/brisa-initramfs`) with:
   * `/init` (permissions `0755`, executable by the kernel)
   * `/dev` (required so the kernel's `CONFIG_DEVTMPFS_MOUNT=y` can automatically attach virtual device nodes such as `/dev/console` and `/dev/tty0` before `/init` runs)
   * `/proc` and `/sys` (mount points for upcoming kernel virtual filesystems)
3. **Archives and compresses** the directory tree into `build/initramfs.cpio.gz` using `cpio --format=newc` and `gzip`.

---

## Building with `make` ([`Makefile`](../Makefile))

The `Makefile` at the repository root wraps the scripts so the system builds and boots with one command (run inside Linux/WSL):

| Command | What it does |
| :--- | :--- |
| `make` | Runs `build-initramfs.sh` to produce `build/initramfs.cpio.gz`. It only rebuilds when a source file, a file under `etc/` or `share/`, or a build script changed. |
| `make kernel` | Downloads, verifies and builds the pinned kernel into `build/bzImage` (see [`docs/02`](02-kernel-build.md)). |
| `make run` | Builds if needed, then boots QEMU with `run-qemu.sh`. |
| `make run-serial` | Same, without a window: the console is the serial port in the terminal (see below). |
| `make test` | Runs the automated boot test (see below). |
| `make check` | Runs GCC's static analyzer on all C sources (see below). |
| `make clean` | Deletes `build/init`, `build/sh`, `build/initramfs.cpio.gz` and `build/boot-test.log`. It keeps `build/bzImage`, because the kernel is built outside the repository and takes long to rebuild. |

The scripts are invoked with `bash` explicitly, so they work even if their executable bit is lost (e.g. when the repository is edited from Windows).

---

## Booting in QEMU ([`scripts/run-qemu.sh`](../scripts/run-qemu.sh))

We test our operating system inside QEMU using hardware virtualization:

```bash
qemu-system-x86_64 \
    -enable-kvm \
    -m 512M \
    -kernel "$BUILD_DIR/bzImage" \
    -initrd "$BUILD_DIR/initramfs.cpio.gz" \
    -vga virtio \
    -append "console=tty0"
```

* **`-enable-kvm`**: Uses the host CPU's hardware virtualization (`/dev/kvm`) for near-native boot speed. The script only adds it when `/dev/kvm` is readable and writable by the current user; otherwise it prints a notice and QEMU falls back to software emulation (TCG), which works everywhere (e.g. CI runners without KVM) but boots much slower.
* **`-m 512M`**: Allocates 512 MB of virtual RAM to the guest OS.
* **`-kernel` / `-initrd`**: Loads our compiled Linux kernel and `initramfs` directly without needing a disk bootloader yet.
* **`-vga virtio`**: Attaches QEMU's VirtIO virtual GPU so our framebuffer console (and future graphical desktop) renders in the QEMU window.
* **`-append "console=tty0"`**: Directs kernel boot messages and `/init`'s standard output to the virtual graphical screen (`tty0`).

### Serial console mode (`make run-serial`)

`run-qemu.sh serial` (or `make run-serial`) boots without a window. It replaces `-vga virtio` with **`-nographic`** and the kernel command line with **`console=ttyS0`**:

* `-nographic` connects the guest's first serial port (`ttyS0`) to the terminal that launched QEMU (standard input and output).
* `console=ttyS0` makes the serial port the kernel console and therefore `/dev/console`, which is what `/init` and the shell read from and write to.

Kernel messages, the boot banner and the `brisa>` prompt all appear in the terminal, and keystrokes go to the shell. This is what allows scripts and automated tests to drive the system without a screen. To quit QEMU from this mode, press `Ctrl+A` then `X` (or type `poweroff` in the shell).

---

## Automated Boot Test (`make test`, [`scripts/boot-test.sh`](../scripts/boot-test.sh))

`make test` builds the initramfs if needed and runs `scripts/boot-test.sh`, which checks the whole system end to end without a screen:

1. Starts `run-qemu.sh serial` as a bash **coprocess**, so the script can read QEMU's serial output and write to its input.
2. Waits for each expected string in the output, in order:
   * `Boot Successful` (our `/init` is running), then `[OK] Mounted proc on /proc`, then the `brisa> ` prompt.
   * Sends `help`, `mem` and `ls /proc`, expecting `Available commands:`, `MemTotal:` and `meminfo`, each followed by a new prompt.
   * Sends `poweroff`, expects the kernel's `reboot: Power down` and checks that QEMU exits.
3. Prints a `[PASS]` line per check and `Boot test passed.` at the end, exiting with status `0`.

The test fails immediately (exit status `1`, with a `[FAIL]` line) if:

* the kernel prints `Kernel panic` (for example, if `/init` exits);
* an expected string does not appear in time (180 s for the boot, to allow for software emulation without KVM; 30 s per later step);
* QEMU exits early or does not exit after `poweroff`.

The complete serial output is saved to `build/boot-test.log` for debugging failures. The test uses only bash and the tools already needed to build and run the system.

---

## Continuous Integration ([`.github/workflows/ci.yml`](../.github/workflows/ci.yml))

GitHub Actions runs the same commands on every push and pull request that touches non-documentation files (changes limited to `docs/**` or `*.md` skip the `build-and-test` job), on an `ubuntu-24.04` runner:

1. Installs the build tools (`build-essential flex bison bc libelf-dev libssl-dev cpio qemu-system-x86`).
2. Opens `/dev/kvm` to the runner user when it exists, so the boot test uses KVM (otherwise `run-qemu.sh` falls back to software emulation).
3. Restores `build/bzImage` from the cache. The cache key is the hash of `kernel/minimal.config` and `scripts/build-kernel.sh`, so the kernel (about 16 minutes on a runner) is only rebuilt when one of them changes.
4. Runs `make kernel` (only on a cache miss), `make` and `make test`.
5. Uploads `build/boot-test.log` as the `boot-test-log` artifact, also when the test fails, to debug failures from the run's page.

Before building, CI clones the companion apps (`explorer`, `settings`, `terminal`, `text-editor`; see [`16-apps.md`](16-apps.md)) from the `main` branch of their public repositories into `../brisa-apps/`, so `make` bundles them and `make test` runs their unit and QEMU tests. A failed clone fails the run. Because the apps are not pinned, a change merged in one of them can turn this CI red without any change in this repository.

A push to `main` that merges a pull request skips `make` and `make test` when that pull request's head commit has a successful CI run and the same tree as the pushed commit: the result would be identical. The cache steps, `make check` (which builds the third-party dependencies missing from the cache) and the kernel build still run, because caches saved by a pull request are only visible to that pull request; this way `main` keeps saving the caches every later pull request restores. A direct push, a merge whose tree differs from the tested head (for example, when `main` moved after the pull request's CI) or a pull request without a green run gets the full CI.

### PR bot ([`.github/workflows/pr-bot.yml`](../.github/workflows/pr-bot.yml))

When CI finishes on a pull request, the bot:

- **CI passed:** merges it with a merge commit, deletes its branch and starts CI on `main`, but only if the project owner opened it from a branch of this repository, pushed the tested commit, and it is not a draft. Other pull requests wait for a manual merge. If the merge fails (for example, because of a conflict), it comments with the error.
- **CI failed or timed out:** comments on the pull request, whoever opened it, with the failed steps and a link to the run.

Mark a pull request as a draft to keep the bot from merging it; marking it as ready runs CI again. Pull requests that change `.github/workflows/` must be merged manually, because the bot's token is not allowed to modify workflows. The bot runs with write access, so it must never check out or execute code from a pull request.

A red run on `main` means the system no longer boots or behaves as tested: fix it before adding anything else.

---

## Warnings and Static Analysis (`make check`)

* All C code is compiled with **`-Wall -Wextra -Werror`**: any compiler warning stops the build, so warnings never pile up.
* **`make check`** runs GCC's built-in static analyzer (**`-fanalyzer`**) on every C source, also with `-Werror`. It follows the possible paths through each function and reports bugs such as memory leaks, use after free, double `fclose()`, NULL dereferences and file descriptor leaks. It is part of GCC, so it needs no extra tools.
* CI runs `make check` before building anything else, so a new warning or analyzer finding turns the run red.

When adding a C source file, add it to `C_SOURCES` in the `Makefile` so it is analyzed.
