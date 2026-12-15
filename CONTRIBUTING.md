# Contributing to BrisaOS

Thank you for your interest in contributing to **BrisaOS**! This guide explains how to pick a task, set up your build environment, follow the project's technical constraints, verify your changes, and open a pull request.

All code, comments, commit messages, pull requests, and documentation in this repository are in **English**.

---

## 1. Where to Start (What to Work On)

BrisaOS is organized around [`ROADMAP.md`](ROADMAP.md), which splits development into numbered phases and `X.Y` tasks, each with an explicit **Done when** verification criterion.

Good ways to find a task:

1. **GitHub Issues:** Check issues labeled `good first issue` or `help wanted`.
2. **Roadmap tasks:** Browse unchecked `[ ]` items in the active phase of [`ROADMAP.md`](ROADMAP.md) (currently **Phase 11: Core applications** — e.g. `11.5` Task Manager, `11.6` Image Viewer — followed by **Phase 12: System services**).
3. **Open bugs:** Check [`BUGS.md`](BUGS.md) for entries marked `Open`, or report a new bug with reproduction steps.
4. **Focused improvements:** Unit test coverage, static analyzer fixes, keymaps (`share/keymaps/`), translations (`share/locale/`), or documentation improvements.

> **Coordinate before large changes:** Before starting work on a roadmap task or major refactor, open an issue (or comment on an existing one) so effort is not duplicated and the design is aligned upfront.

---

## 2. Architecture Decision Records (`[DECISION]` Tasks)

Before implementing any roadmap task marked **`[DECISION]`** — or introducing a new external library, protocol, or file format — write an Architecture Decision Record (ADR) in [`docs/decisions/`](docs/decisions/README.md) first:

1. Read existing ADRs in [`docs/decisions/README.md`](docs/decisions/README.md) so you understand past choices (`musl`, Wayland, custom C++ toolkit without STL/exceptions/RTTI, GNU bash, etc.).
2. Copy [`docs/decisions/0000-template.md`](docs/decisions/0000-template.md) to `docs/decisions/NNNN-short-title.md` using the next unused number.
3. Fill in the context, options considered (with trade-offs), proposed decision, and consequences with status **Proposed**, and add it to the index in [`docs/decisions/README.md`](docs/decisions/README.md).
4. Open a PR for the ADR alone so a maintainer can review and accept it before code is written.

---

## 3. Setting Up Your Development Environment

BrisaOS builds and runs on **Linux x86_64** (native Linux or Windows **WSL2**). Ubuntu 24.04 is the reference environment used in [`.github/workflows/ci.yml`](.github/workflows/ci.yml).

### Install host packages (Ubuntu / Debian)

```bash
sudo apt-get update
sudo apt-get install -y --no-install-recommends \
  build-essential musl-tools flex bison bc libelf-dev libssl-dev libexpat1-dev cpio qemu-system-x86 \
  dosfstools e2fsck-static e2fsprogs tzdata ca-certificates bzip2 openssl \
  meson ninja-build pkg-config python3-mako python3-yaml curl git python3
```

> **WSL2 performance tip:** Clone the repository inside the Linux filesystem (e.g. `~/brisaos`) rather than `/mnt/c/...` or `/mnt/d/...` for much faster builds. (`scripts/build-kernel.sh` already caches the kernel source tree under `~/.cache/brisa-kernel`.)

### First build and sanity check

```bash
make kernel       # Downloads, verifies, and compiles Linux 6.18.65 + modules (once)
make              # Builds pinned third-party libraries and build/initramfs.cpio.gz
make unit-test    # Runs host-side C and C++ unit tests
make run-serial   # Boots headless in QEMU (exit with Ctrl+A, X)
```

Third-party dependencies (bash, mbedTLS, FreeType/HarfBuzz, image libs, Wayland, `libxkbcommon`, `havoc`, Mesa) are compiled once by `scripts/build-*.sh` into `build/` and skipped on later runs. To force a rebuild of one dependency after modifying its script, delete its subdirectory under `build/`.

### Working with companion core apps (optional)

Phase 11 core GUI apps live in separate repositories under [`github.com/brisaos`](https://github.com/brisaos) (`terminal`, `explorer`, `settings`, `text-editor`).

- You do **not** need them to work on `brisaos/brisaos`: `scripts/build-apps.sh` and `scripts/test-{terminal,explorer,settings,editor}.sh` skip cleanly when no sibling apps are checked out.
- If you want to build or test them alongside the OS, clone them into `../brisa-apps/<app>` (or `./apps/<app>`) and run `make` or `make run-app APP=<name>`.

### Fast UI iteration on the host (no QEMU)

On a Linux Wayland desktop or WSLg, you can incrementally rebuild `libui.a` and launch any Wayland UI app directly on your host compositor:

```bash
make list-apps
make build-app APP=ui-gallery
make run-app APP=ui-gallery ARGS="--theme dark --lang es"
```

---

## 4. Development & Pull Request Workflow

1. **Fork and branch from `main`:**
   Keep `main` clean and create one short-lived branch per task or bug fix named `<type>/<short-topic>` (for example `feat/task-manager`, `fix/devd-hotplug-race`, `docs/compositor-api`).
2. **Keep changes simple and surgical:**
   - Write the minimum code that solves the task. Minimal RAM/CPU and zero bloat are core project goals.
   - Touch only what the task requires; avoid unrelated reformatting or refactoring in the same PR.
3. **Use Conventional Commits with a scope:**
   Examples: `feat(compositor): ...`, `fix(init): ...`, `test(net): ...`, `docs(ui): ...`, `chore(ci): ...`.
4. **Update documentation and trackers in the same PR:**
   - Update or add the relevant numbered guide in `docs/` when adding or changing components or behavior.
   - Check off `[x]` in [`ROADMAP.md`](ROADMAP.md) in the commit that satisfies a task's **Done when** criterion.
   - Record any newly discovered bug in [`BUGS.md`](BUGS.md) (fix it in your PR if it blocks your work or was introduced by it; otherwise log it as `Open`).
5. **Verify your changes locally** (see Section 6).
6. **Open a Pull Request against `main`:**
   - Use a Conventional Commit title.
   - Fill out the PR template (summary, roadmap task or issue link, verification run).
   - Ensure GitHub Actions CI passes.

---

## 5. Coding Standards and Constraints

### C (`init/`, `src/utils/`, `src/devd/`, `src/net/`, `src/gfx/*.c`)

- 4-space indentation, `snake_case`, `static` for file-local functions, and a one-line `/* ... */` comment above non-obvious functions.
- Built with `musl-gcc -static -Wall -Wextra -Werror -O2` and checked with GCC `-fanalyzer` (`make check`). Warnings are errors.
- Always handle real syscall failures (`mount`, `fork`, `open`, etc.) and report them clearly.
- Console messages use `[OK]`, `[ERR]`, or `[INIT]` prefixes (see `init/init.c`).
- **`PID 1` (`init/`) must never exit** — exiting causes an immediate kernel panic.
- Adding files: new utilities in `src/utils/*.c` are auto-discovered (`UTIL_SOURCES`); other C source files must be added to `C_SOURCES` and headers to `SOURCES` in [`Makefile`](Makefile).

### C++17 (`src/gfx/*.cpp`, `src/compositor/`, `src/ui/`, `src/desktop/`)

- 4-space indentation, `PascalCase` types, `snake_case` functions and variables, organized in namespaces (`gfx`, `comp`, `ui`, `desktop`).
- Built with `REALGCC=g++ musl-gcc -std=c++17 -fno-exceptions -fno-rtti -nostdinc++ -Wall -Wextra -Werror -O2`:
  - **No exceptions**, **no RTTI**, and **no C++ standard library (`<vector>`, `<string>`, etc.)**.
  - Use the toolkit's lightweight containers (such as `ui::Vec`, `ui::String`, and `ui::Callback` in [`src/ui/base.hpp`](src/ui/base.hpp)) and C headers (`<stdint.h>`, `<string.h>`, etc.).
- Adding files: add new `.cpp` files to `CXX_SOURCES`, `UI_SOURCES`, or `DESKTOP_SOURCES`, headers to `SOURCES`, `UI_HEADERS`, or `DESKTOP_HEADERS`, and unit tests to `TEST_SOURCES` / `CXX_TEST_SOURCES` plus the `unit-test` recipe in [`Makefile`](Makefile).

### General rules

- **Line endings:** `*.sh` and `Makefile` must use LF (enforced by [`.gitattributes`](.gitattributes)).
- **No generated artifacts:** Never commit anything under `build/` or `rootfs/`, or binary images/archives.
- **No unapproved dependencies:** Do not add new libraries or host build tools without first discussing and recording an ADR.
- **Original / open-source assets only:** Never submit Microsoft/Windows proprietary fonts, icons, wallpapers, sounds, or code.

---

## 6. Testing and Verification

Iterate with the narrowest check that covers your change, then run the full suite once before opening a code PR:

| What changed | While iterating | Before opening a PR |
| :--- | :--- | :--- |
| Docs / Markdown only | Review links & formatting | Review diff (CI skips pure-doc PRs) |
| `etc/` or `share/` data | `make` + relevant `scripts/test-*.sh` | `make check && make && make test` |
| C / C++ code with unit tests | `make unit-test` | `make check && make && make test` |
| `init`, `devd`, utilities, networking | `make check && make` + matching `scripts/test-*.sh` | `make check && make && make test` |
| Compositor, UI toolkit, desktop shell | `make unit-test` + `make screenshot-test` (or matching `scripts/test-*.sh`) | `make check && make && make test` |
| `kernel/minimal.config` | `make kernel` | `make kernel && make check && make && make test` |

### Adding tests

- Add host-side unit tests under `tests/` whenever logic does not require `PID 1` or a VM.
- If you add or change behavior visible on the serial console (for example a new shell utility), add a `check_command` check to [`scripts/boot-test.sh`](scripts/boot-test.sh).
- For intentional visual changes that cause `make screenshot-test` to fail against old reference PNGs, run `make update-screenshots` and **visually inspect** every updated image in `tests/screenshots/` before committing.

---

## 7. AI-Assisted Contributions

AI coding tools are welcome, and this repository includes [`AGENTS.md`](AGENTS.md) (and [`CLAUDE.md`](CLAUDE.md)) with project-specific rules for agents. However, **you are responsible for every line you submit**: please read, understand, and locally test your PR before requesting review.

---

## 8. Community & Security

- Please follow our [`CODE_OF_CONDUCT.md`](CODE_OF_CONDUCT.md) in all issues, pull requests, and discussions.
- Do not report security vulnerabilities publicly — follow [`SECURITY.md`](SECURITY.md).
