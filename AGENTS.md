# AGENTS.md

Instructions for AI coding agents working on this repository. Read this file before making changes.

## Project

WinLinux: an OS built on the official **Linux kernel** (6.18, x86_64) with a fully custom user space. The goal is a lightweight desktop with a **Windows 11-inspired** look and workflow. See [`docs/01-architecture.md`](docs/01-architecture.md) for the layers and boot sequence.

- **C**: `init` (PID 1), virtual filesystems, kernel interfaces (DRM/KMS, evdev), core utilities.
- **C++**: compositor, UI framework, desktop components, native apps.
- **Current stage:** kernel + robust `init` supervisor + full `/bin/sh` + core utilities (`src/utils/`), booting from an ext4 disk or the initramfs in QEMU, with a device manager (`devd`: hotplug, module autoload, USB automount), RTC time and time zones, and console keyboard layouts; static analysis, unit tests, automated boot and integration tests, and CI (roadmap Phases 0–5 done, milestone `v0.6`). No networking or graphics yet. Next tasks and their success criteria are in [`ROADMAP.md`](ROADMAP.md).

| Path | Contents |
| :--- | :--- |
| `init/` | PID 1 (`init.c`, `service.c`): mounts virtual filesystems, handles signals, reaps orphans, supervises `etc/services.d/` |
| `src/shell/` | Built-in command shell (`shell.c`, `parser.c`, `exec.c`, `lineedit.c`) installed as `/bin/sh` |
| `src/utils/` | Standalone static `musl` core utilities installed into `/bin` and `/sbin` |
| `src/devd/` | Device manager daemon (`/sbin/devd`): kernel uevents, `/dev` nodes, permissions, symlinks |
| `etc/` | Base system config (`hostname`, `services.d/`) copied into the initramfs |
| `share/` | Read-only data installed to `/usr/share` (e.g. `keymaps/`) |
| `tests/` | Host-side C unit tests (`make unit-test`) |
| `kernel/minimal.config` | Saved kernel configuration |
| `Makefile` | Entry point for every build, run and test command (see below) |
| `.github/workflows/ci.yml` | CI: `make check`, `make kernel` (cached), `make`, `make test` (includes `unit-test`) on every push and PR |
| `docs/decisions/` | Architecture decision records |
| `scripts/` | `build-kernel.sh` (`make kernel`, also builds `build/modules`), `build-initramfs.sh`, `build-disk.sh`, `run-qemu.sh` (window or serial), `boot-test.sh` (`make test`), QEMU integration tests (`test-*.sh`), helpers (`uapi-headers.sh`, `install-zoneinfo.sh`), `measure-boot.sh` (size and boot time) |
| `docs/` | One numbered doc per component, in English |
| `BUGS.md` | Log of bugs discovered during development and their resolution status |
| `build/`, `rootfs/` | Generated output, ignored by Git. Never commit binaries. |

## Build and run

Everything builds and runs inside Linux (WSL/Ubuntu) with `musl-tools` (`musl-gcc`) installed, not on Windows directly.

```bash
make kernel      # downloads, verifies and builds build/bzImage (see below)
make             # compiles init, shell, and core utilities statically with musl-gcc -> build/initramfs.cpio.gz
make run         # boots build/bzImage + initramfs in a QEMU window (uses KVM when available)
make run-serial  # same, without a window: console on the serial port in this terminal
make unit-test   # runs host-side C unit tests (tests/)
make test        # runs unit-test, headless boot-test, and QEMU integration tests (exit 0 = pass)
make check       # musl-gcc static analyzer (-fanalyzer -Werror) on all C and test sources
make clean       # removes generated binaries, initramfs, and test outputs under build/ (keeps build/bzImage)
```

`make kernel` downloads the pinned kernel, verifies its checksum and builds `build/bzImage` and the XZ-compressed modules in `build/modules/` from `kernel/minimal.config` (takes minutes; needed once, and after changing the kernel config). See [`docs/02-kernel-build.md`](docs/02-kernel-build.md).

## Working principles

These favor caution over speed. For trivial changes (typos, one-liners), use judgment.

### 1. Think before coding
- State your assumptions. If something is ambiguous, ask instead of guessing.
- If there are several reasonable interpretations, present them; don't pick one silently.
- If a simpler approach exists than the one requested, say so.
- If something is unclear, stop and name exactly what is confusing.

### 2. Simplicity first
- Write the minimum code that solves the problem. No speculative features, options, or abstractions for single-use code.
- No error handling for impossible situations. Do handle real failures of system calls (`mount`, `fork`, `open`...) and report them.
- If 200 lines could be 50, rewrite it. Ask: would a senior engineer call this overcomplicated?
- This matters doubly here: "minimal RAM/CPU, zero bloat" is a project goal.

### 3. Surgical changes
- Touch only what the task requires. Don't reformat, refactor, or "improve" adjacent code.
- Match the existing style (see Conventions).
- Remove imports/variables/functions that *your* change made unused. Mention pre-existing dead code; don't delete it unless asked.
- Every changed line should trace back to the request.

### 4. Goal-driven execution
- Turn each task into a verifiable goal before starting, e.g. "add `ls`" → "`ls /proc` lists entries and directories end in `/`".
- For multi-step work, state a short plan with a check per step:
  `1. <step> → verify: <check>`
- When asked to complete a multi-task roadmap phase, work through all requested `X.Y` tasks without stopping partway unless blocked by a `[DECISION]` record or a new dependency. Verify and commit each `X.Y` task individually once it passes, on its own branch and pull request (see Conventions).
- Verify before claiming success. Before every commit, run inside Linux/WSL:
  ```bash
  make check && make && make test   # all must succeed (make test also runs unit-test)
  ```
  (run `make kernel` first if `build/bzImage` or `build/modules` is missing or you changed `kernel/minimal.config`). If you could not run them, say so explicitly instead of implying it works.
- When you add or change behavior that the system shows on the serial console, add a check for it to `scripts/boot-test.sh` (e.g. a new shell command → a `check_command` line), so `make test` keeps covering it.
- After pushing any non-documentation change (skip for pure doc updates), CI ([`.github/workflows/ci.yml`](.github/workflows/ci.yml)) runs the same commands: you must inspect the GitHub Actions run for that commit using `gh` (e.g., `gh pr checks --watch`, or `gh run list --commit <sha>` and `gh run watch <id> --exit-status`, in foreground or background). If CI fails, diagnose the failure and keep fixing until CI passes.

## Conventions

- **C style:** 4-space indent, `static` for file-local functions, `snake_case`, a one-line `/* ... */` comment above non-obvious functions. Built with `musl-gcc -static -Wall -Wextra -Werror -O2`: warnings are errors. New utilities in `src/utils/*.c` are picked up automatically (`UTIL_SOURCES`); other new C files go in `C_SOURCES` and headers in `SOURCES` in the `Makefile`.
- **Console messages:** prefix with `[OK]`, `[ERR]`, or `[INIT]` as in `init/init.c`.
- **PID 1 must never exit** (the kernel panics). Any change to `init` must preserve that.
- **Docs:** every new component or behavior change updates or adds a numbered file in `docs/` (English) in the same commit.
- **Bugs:** record every bug discovered during development in [`BUGS.md`](BUGS.md). If the bug is caused by the current task or blocks continued work, fix it immediately and update its entry; otherwise, leave it recorded in `BUGS.md` and wait for project owner authorization before fixing it.
- **Decisions:** before choosing between significant alternatives (libraries, protocols, formats, anything marked **[DECISION]** in `ROADMAP.md`), write a record in [`docs/decisions/`](docs/decisions/README.md) from its template and ask the project owner to accept it. Read existing records before changing something they cover.
- **Commits:** Conventional Commits with a scope, e.g. `feat(shell): ...`, `fix(init): ...`, `chore: ...`, `docs: ...`.
- **Branches and pull requests:** all work happens on a branch, never directly on `main`. Create one branch per roadmap task (`X.Y`) or per unrelated fix, named `<type>/<short-topic>` with the commit types above (e.g. `feat/compositor-core`, `fix/devd-hotplug-race`, `docs/adr-0013`), branched from an up-to-date `main`. Push the branch and open a pull request with `gh pr create` whose title is a Conventional Commit and whose body links the roadmap task and lists how it was verified. CI must pass on the PR; fix failures on the same branch. The project owner reviews and merges; merge only when the owner asks, then delete the branch. Keep branches short-lived: merge each task as soon as its PR is green and reviewed (never batch a whole phase into one PR), and start the next task's branch from the updated `main`. When a roadmap phase is complete, tag its milestone on `main` (e.g. `v0.9` for Phase 8) once the owner asks.
- **Line endings:** `*.sh` and `Makefile` must stay LF (enforced by `.gitattributes`).
- **Language:** code, comments, and docs in English.

## Do not

- Commit anything under `build/` or `rootfs/`, or generated images/archives.
- Add dependencies (libraries, tools) without asking first.
- Commit or push to `main`, merge pull requests, or rewrite Git history unless the user asks.
- Leave CI red: if a change breaks the GitHub Actions run, fix it or revert it.
