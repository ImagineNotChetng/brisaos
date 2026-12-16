# AGENTS.md

Instructions for AI coding agents working on this repository. Read this file before making changes.

## Project

BrisaOS: an OS built on the official **Linux kernel** (6.18, x86_64) with a fully custom user space. The goal is a lightweight desktop with a **Windows 11-inspired** look and workflow. See [`docs/01-architecture.md`](docs/01-architecture.md) for the layers and boot sequence.

- **C**: `init` (PID 1), virtual filesystems, kernel interfaces (DRM/KMS, evdev), core utilities.
- **C++**: compositor, UI framework, desktop components, native apps.
- **Current stage:** roadmap Phases 0–10 done and Phase 11 (core applications) underway (`11.1`–`11.4` implemented in companion repositories under `brisa-apps/`; `11.5` Task Manager and `11.6` Image Viewer are next). The system boots from an ext4 disk or the initramfs in QEMU with a supervising `init`, GNU bash as `/bin/bash` and `/bin/sh`, core utilities, `devd` (hotplug, module autoload, USB automount), networking (DHCP, DNS, HTTP/TLS, firewall), DRM/KMS graphics with text and images, a Wayland compositor (software or Mesa GPU backend), an own C++ UI toolkit, and a desktop shell (taskbar, Start menu, notifications, quick settings, lock screen, virtual desktops). Next tasks and their success criteria are in [`ROADMAP.md`](ROADMAP.md).

| Path | Contents |
| :--- | :--- |
| `init/` | PID 1 (`init.c`, `service.c`, ...): mounts filesystems, handles signals, reaps orphans, supervises `etc/services.d/`, root device, fstab, persistent logs, zram, RTC |
| `src/utils/` | Standalone static `musl` core utilities installed into `/bin` and `/sbin` |
| `src/devd/` | Device manager daemon (`/sbin/devd`): kernel uevents, `/dev` nodes, permissions, symlinks |
| `src/net/` | Networking (C): netlink, DHCP client, `netd`/`netctl`, HTTP fetch, firewall (`fwctl`) |
| `src/gfx/` | DRM/KMS and evdev (C), 2D canvas, text, images, cursor (C++), test/demo programs |
| `src/compositor/` | Wayland compositor (C++): outputs (DRM, GBM/GPU), xdg-shell, layer-shell, decorations, snapping, session lock, workspaces |
| `src/ui/` | Own C++ UI toolkit (widgets, layout, theme, animation, a11y, i18n) and `ui-gallery` |
| `src/desktop/` | Desktop shell (`desktop-shell`): wallpaper, taskbar, Start menu, Alt+Tab, notifications, quick settings, lock screen, Task View |
| `protocols/` | Wayland protocol XML (own `brisa-shell-v1`, `wlr-layer-shell`) |
| `etc/` | Base system config (`hostname`, `fstab`, `devd.rules`, `services.d/`, ...) copied into the image |
| `share/` | Read-only data installed to `/usr/share` (`keymaps/`, `icons/`, `locale/`, `wallpapers/`, `apps/`) |
| `tests/` | Host-side C and C++ unit tests (`make unit-test`), screenshot references (`tests/screenshots/`) |
| `kernel/minimal.config` | Saved kernel configuration |
| `Makefile` | Entry point for every build, run and test command (see below) |
| `.github/workflows/ci.yml` | CI: `make check`, `make kernel` (cached), `make`, `make test` on every push and PR that is not only docs/Markdown |
| `.github/dependabot.yml` | Dependabot: monthly pull requests updating the GitHub Actions used by CI (not the `scripts/build-*.sh` dependencies) |
| `docs/decisions/` | Architecture decision records |
| `scripts/` | `build-kernel.sh`, `build-initramfs.sh`, `build-disk.sh`, `run-qemu.sh`, third-party builds (`build-bash.sh` with its `patches/`, `build-mbedtls.sh`, `build-text-deps.sh`, `build-image-libs.sh`, `build-wayland.sh`, `build-havoc.sh`, `build-mesa.sh`, `gen-wayland-protocols.sh`), `boot-test.sh`, QEMU integration tests (`test-*.sh`), screenshot harness, `measure-boot.sh` |
| `docs/` | One numbered doc per component, in English |
| `BUGS.md` | Log of bugs discovered during development and their resolution status |
| `build/`, `rootfs/` | Generated output, ignored by Git. Never commit binaries. |

## Build and run

Everything builds and runs inside Linux (WSL/Ubuntu), not on Windows directly. The packages CI installs (see [`ci.yml`](.github/workflows/ci.yml)) are the reference list: `musl-tools`, `qemu-system-x86`, `meson`, `ninja-build`, `python3-mako`, among others.

```bash
make kernel             # downloads, verifies and builds build/bzImage + build/modules (slow, see below)
make                    # builds everything statically with musl-gcc -> build/initramfs.cpio.gz
make disk               # GPT disk image (EFI + ext4 root) from rootfs/
make run / run-serial   # boots the initramfs in QEMU, with a window or on the serial port
make run-disk / run-disk-serial  # same, booting from the disk image
make list-apps          # lists BrisaOS Wayland apps runnable directly on the host
make build-app APP=...  # incrementally builds libui.a and one Wayland app (no initramfs)
make run-app APP=... [ARGS="..."]  # builds and runs a BrisaOS Wayland app directly on host Wayland (WSLg/Linux, no QEMU)
make unit-test          # host-side C and C++ unit tests (tests/)
make screenshot-test    # only the QEMU screenshot tests (gfx, ui-gallery, desktop)
make update-screenshots # recaptures reference PNGs in tests/screenshots/ (only when a visual change is intended)
make test               # unit-test + every QEMU boot and integration test (slow; exit 0 = pass)
make check              # builds third-party deps if missing, then GCC -fanalyzer on all C and C++ sources
make clean              # removes what `make` builds under build/ (keeps build/bzImage and third-party deps)
```

Third-party components (bash, mbedTLS, FreeType/HarfBuzz, image libs, Wayland, xkbcommon, havoc, Mesa) are built once by the `scripts/build-*.sh` scripts into `build/` and skipped while their outputs exist; to rebuild one after changing its script, delete its directory under `build/`. Everything is linked statically except Mesa (dynamic, see [ADR 0016](docs/decisions/0016-mesa-gpu-build.md)).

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
- Verify before claiming success, but spend time only where it buys confidence. Slow steps (`make kernel`, `make test`, QEMU boots, watching CI) run only when the change can affect what they check:

  | Change | Run |
  | :--- | :--- |
  | Docs, comments, `BUGS.md`, `ROADMAP.md`, agent instructions | Nothing |
  | `etc/`, `share/` data only | `make` (and the one integration test that covers it, if any) |
  | C/C++ code with unit tests | `make unit-test` while iterating |
  | C/C++ code in general | `make check && make` while iterating |
  | Shell, `init`, `devd`, utilities, networking, boot behavior | the relevant `scripts/test-*.sh` while iterating |
  | Compositor, UI toolkit, desktop shell | `make unit-test` and the relevant `test-compositor*.sh` / `test-ui-gallery.sh` / `test-desktop.sh` (or `make screenshot-test`) while iterating |
  | Any of the code rows above, when the change is finished | full `make check && make && make test` once, before committing |
  | `kernel/minimal.config` | `make kernel` (otherwise only if `build/bzImage` or `build/modules` is missing) |

  - Iterate with the narrowest check that exercises the change; run the full `make check && make && make test` once when the change is finished, not after every edit, and don't re-run it if nothing relevant changed since the last pass.
  - When a visual change is intended and screenshot tests fail only because of it, run `make update-screenshots` and review the new PNGs instead of chasing the old references.
  - Don't rebuild or re-run something just to "double-check" a result you already have.
  - If you skipped or could not run a check, say so explicitly instead of implying it works.
- When you add or change behavior that the system shows on the serial console, add a check for it to `scripts/boot-test.sh` (e.g. a new shell command → a `check_command` line), so `make test` keeps covering it.
- After pushing a non-documentation change, check the CI result ([`.github/workflows/ci.yml`](.github/workflows/ci.yml)) for that commit with `gh` (e.g. `gh pr checks`, or `gh run watch <id> --exit-status` in the background while you do other work); don't block waiting on it if there is other work to do. Skip it for pure doc changes. If CI fails, diagnose the failure and keep fixing until CI passes.

## Conventions

- **C style:** 4-space indent, `static` for file-local functions, `snake_case`, a one-line `/* ... */` comment above non-obvious functions. Built with `musl-gcc -static -Wall -Wextra -Werror -O2`: warnings are errors. New utilities in `src/utils/*.c` are picked up automatically (`UTIL_SOURCES`); other new C files go in `C_SOURCES` and headers in `SOURCES` in the `Makefile`.
- **C++ style:** 4-space indent, `PascalCase` types, `snake_case` functions and variables, code inside namespaces (`gfx`, `ui`, ...), toolkit containers such as `ui::Vec` instead of the standard library. Built as C++17 with `-fno-exceptions -fno-rtti -Wall -Wextra -Werror -O2` against musl (no exceptions, no RTTI). New files go in `CXX_SOURCES`, `UI_SOURCES` or `DESKTOP_SOURCES`, their headers in `SOURCES`, `UI_HEADERS` or `DESKTOP_HEADERS`, and new unit tests in `TEST_SOURCES` / `CXX_TEST_SOURCES` plus the `unit-test` target.
- **Console messages:** prefix with `[OK]`, `[ERR]`, or `[INIT]` as in `init/init.c`.
- **PID 1 must never exit** (the kernel panics). Any change to `init` must preserve that.
- **Docs:** every new component or behavior change updates or adds a numbered file in `docs/` (English) in the same commit.
- **Bugs:** record every bug discovered during development in [`BUGS.md`](BUGS.md). If the bug is caused by the current task or blocks continued work, fix it immediately and update its entry; otherwise, leave it recorded in `BUGS.md` and wait for project owner authorization before fixing it.
- **Decisions:** before choosing between significant alternatives (libraries, protocols, formats, anything marked **[DECISION]** in `ROADMAP.md`), write a record in [`docs/decisions/`](docs/decisions/README.md) from its template and ask the project owner to accept it. Read existing records before changing something they cover.
- **Commits:** Conventional Commits with a scope, e.g. `feat(shell): ...`, `fix(init): ...`, `chore: ...`, `docs: ...`.
- **Branches and pull requests:** all work happens on a branch, never directly on `main`. Create one branch per roadmap task (`X.Y`) or per unrelated fix, named `<type>/<short-topic>` with the commit types above (e.g. `feat/compositor-core`, `fix/devd-hotplug-race`, `docs/adr-0013`), branched from an up-to-date `main`. Push the branch and open a pull request with `gh pr create` whose title is a Conventional Commit and whose body links the roadmap task and lists how it was verified. CI must pass on the PR; fix failures on the same branch. The PR bot ([`pr-bot.yml`](.github/workflows/pr-bot.yml)) merges the owner's non-draft pull requests and deletes their branch as soon as CI passes, so open a PR as a draft (`gh pr create --draft`) when the owner should review it first or it is not ready to land. Pull requests from anyone else, and those that change `.github/workflows/`, are merged manually by the owner; never merge one yourself unless the owner asks. Keep branches short-lived: let each task land as soon as its PR is green (never batch a whole phase into one PR), and start the next task's branch from the updated `main`. When a roadmap phase is complete, tag its milestone on `main` (e.g. `v0.9` for Phase 8) once the owner asks.
- **Line endings:** `*.sh` and `Makefile` must stay LF (enforced by `.gitattributes`).
- **Language:** code, comments, and docs in English.

## Do not

- Commit anything under `build/` or `rootfs/`, or generated images/archives.
- Add dependencies (libraries, tools) without asking first.
- Commit or push to `main`, merge pull requests, or rewrite Git history unless the user asks.
- Leave CI red: if a change breaks the GitHub Actions run, fix it or revert it.
