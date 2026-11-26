# AGENTS.md

Instructions for AI coding agents working on this repository. Read this file before making changes.

## Project

WinLinux: an OS built on the official **Linux kernel** (6.18, x86_64) with a fully custom user space. The goal is a lightweight desktop with a **Windows 11-inspired** look and workflow. See [`docs/01-architecture.md`](docs/01-architecture.md) for the layers and boot sequence.

- **C**: `init` (PID 1), virtual filesystems, kernel interfaces (DRM/KMS, evdev), core utilities.
- **C++**: compositor, UI framework, desktop components, native apps.
- **Current stage:** kernel + `init` + interactive shell boot in QEMU, with one-command build, automated boot test and CI (roadmap Phase 1 done). No graphics yet. Next tasks and their success criteria are in [`ROADMAP.md`](ROADMAP.md).

| Path | Contents |
| :--- | :--- |
| `init/init.c` | PID 1: mounts `/proc`, `/sys`, `/dev`; respawns `/bin/sh` forever |
| `src/shell/shell.c` | Built-in command shell installed as `/bin/sh` |
| `kernel/minimal.config` | Saved kernel configuration |
| `Makefile` | Entry point for every build, run and test command (see below) |
| `.github/workflows/ci.yml` | CI: `make check`, `make kernel` (cached), `make`, `make test` on every push and PR |
| `docs/decisions/` | Architecture decision records |
| `scripts/` | `build-kernel.sh` (`make kernel`), `build-initramfs.sh`, `run-qemu.sh` (window or serial), `boot-test.sh` (`make test`) |
| `docs/` | One numbered doc per component, in English |
| `build/`, `rootfs/` | Generated output, ignored by Git. Never commit binaries. |

## Build and run

Everything builds and runs inside Linux (WSL/Ubuntu), not on Windows directly.

```bash
make kernel  # downloads, verifies and builds build/bzImage (see below)
make         # compiles init + shell statically -> build/initramfs.cpio.gz (only if sources changed)
make run     # boots build/bzImage + initramfs in a QEMU window (uses KVM when available)
make run-serial  # same, without a window: console on the serial port in this terminal
make test    # boots headless, drives the shell over serial, checks output (exit 0 = pass)
make check   # GCC static analyzer (-fanalyzer -Werror) on all C sources
make clean   # removes build/init, build/sh, build/initramfs.cpio.gz, build/boot-test.log (keeps build/bzImage)
```

`make kernel` downloads the pinned kernel, verifies its checksum and builds `build/bzImage` from `kernel/minimal.config` (takes minutes; needed once, and after changing the kernel config). See [`docs/02-kernel-build.md`](docs/02-kernel-build.md).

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
- Verify before claiming success. Before every commit, run inside Linux/WSL:
  ```bash
  make check && make && make test   # all three must succeed
  ```
  (run `make kernel` first if `build/bzImage` is missing or you changed `kernel/minimal.config`). If you could not run them, say so explicitly instead of implying it works.
- When you add or change behavior that the system shows on the serial console, add a check for it to `scripts/boot-test.sh` (e.g. a new shell command → a `check_command` line), so `make test` keeps covering it.
- After pushing, CI (`.github/workflows/ci.yml`) runs the same commands; check that it is green.

## Conventions

- **C style:** 4-space indent, `static` for file-local functions, `snake_case`, a one-line `/* ... */` comment above non-obvious functions. Built with `gcc -static -Wall -Wextra -Werror -O2`: warnings are errors. New C files go in `C_SOURCES` in the `Makefile`.
- **Console messages:** prefix with `[OK]`, `[ERR]`, or `[INIT]` as in `init/init.c`.
- **PID 1 must never exit** (the kernel panics). Any change to `init` must preserve that.
- **Docs:** every new component or behavior change updates or adds a numbered file in `docs/` (English) in the same commit.
- **Decisions:** before choosing between significant alternatives (libraries, protocols, formats, anything marked **[DECISION]** in `ROADMAP.md`), write a record in [`docs/decisions/`](docs/decisions/README.md) from its template and ask the project owner to accept it. Read existing records before changing something they cover.
- **Commits:** Conventional Commits with a scope, e.g. `feat(shell): ...`, `fix(init): ...`, `chore: ...`, `docs: ...`.
- **Line endings:** `*.sh` and `Makefile` must stay LF (enforced by `.gitattributes`).
- **Language:** code, comments, and docs in English.

## Do not

- Commit anything under `build/` or `rootfs/`, or generated images/archives.
- Add dependencies (libraries, tools) without asking first.
- Push to `main` or rewrite Git history unless the user asks.
- Leave CI red: if a change breaks the GitHub Actions run, fix it or revert it.
