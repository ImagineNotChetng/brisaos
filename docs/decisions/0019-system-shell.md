# 0019: System shell (`/bin/sh`): own shell, `bash`, `dash` or `mksh`

- **Status:** Accepted
- **Date:** 2026-12-12
- **Roadmap task:** none yet (affects 11.7, 14.6–14.8 and every later third-party component that ships shell scripts)

## Context

`/bin/sh` is BrisaOS's own shell (`src/shell/`, ~2,500 lines of C, ~110 KB static with `musl`), written in Phase 3 under the same "own, minimal user space" principle as [ADR 0004](0004-core-utilities.md). It covers interactive use well: `PATH` lookup, pipes, redirections, quoting, `$VAR`, `;`/`&&`/`||`, background jobs, `Ctrl+C`, history, `Tab` completion and UTF-8 line editing. It is supervised by `init` on `tty1`–`tty3` and `ttyS0` (`etc/services.d/tty*.conf`) and is the fallback when no service units exist.

It is not a POSIX shell. It has no `if`/`then`, `while`, `for`, `case`, functions, globbing (`*.txt`), command substitution (`$(...)`), here-documents or arithmetic. Nothing in the system needs these today, but upcoming work will:

- Third-party software (a browser in 11.7, Mesa/driver tooling, future apps) ships `#!/bin/sh` scripts that assume POSIX `sh`.
- The installer, recovery mode and update service (14.4, 14.7, 14.8) are much simpler to write and debug with a scripting-capable shell.
- People coming from other Linux systems expect `sh` scripts to work.

Making the own shell POSIX-compliant is a large, ongoing effort (the POSIX shell grammar, expansions and special built-ins are the hard part, not the line editor). This record compares replacing or complementing it with an existing shell. Project constraints: minimal RAM/disk, static `musl` binaries, licensing compatible with an undecided project license (16.7), and new dependencies need the owner's approval.

Sizes below for `dash` and `mksh` are reference points from the Ubuntu build host (glibc). The `bash` size was measured on the BrisaOS build.

| | `bash` | `dash` | `mksh` | Own shell |
| :--- | :--- | :--- | :--- | :--- |
| POSIX scripting | Yes, plus many extensions (`[[ ]]`, arrays, `{a,b}`) | Yes, strict POSIX only | Yes, plus some ksh extensions (arrays, `[[ ]]`) | No |
| Interactive editing (arrows, history, `Tab`) | Yes (bundled `readline`) | No without `libedit`; basic at best | Yes (built-in emacs/vi modes) | Yes |
| Approx. size | ~1.4 MB static `musl`, stripped (measured); ~1.5 MB dynamic glibc on the host | ~130 KB dynamic | ~300 KB expected (single binary) | ~110 KB static `musl` |
| License | GPLv3+ | BSD-3-Clause | MirOS (permissive, ISC-like) | Project's own |
| Used as `/bin/sh` by | Many distros as login shell; `sh` on Fedora/Arch | Debian, Ubuntu | Android | BrisaOS |
| Upstream activity | Active (GNU) | Active, slow | Slow, essentially one maintainer | Us |

## Options considered

1. **Keep the own shell, extend it toward POSIX as needed**: no dependency, smallest size, full control. Cons: every missing feature (control flow, functions, globbing, `$(...)`, here-docs) is our code to write and test; third-party scripts keep failing until it is complete, which realistically means years of work for full compatibility.
2. **Replace with `bash`**: maximum compatibility, including bash-only scripts (`#!/bin/bash`), and the most familiar interactive shell. Cons: the largest option (roughly 10× the own shell), GPLv3+ (source must be offered with releases, and it constrains the license choice in 16.7), more startup memory per shell instance, and many features BrisaOS does not need.
3. **Replace with `dash`**: small, fast, strict POSIX and the reference `/bin/sh` on Debian/Ubuntu, so third-party `sh` scripts are well tested against it. Permissive license. Cons: poor interactive experience (no arrow-key history or `Tab` completion without adding `libedit`), so on its own it would be a regression on the consoles. It fits best as a script interpreter next to an interactive shell.
4. **Replace with `mksh`**: a single small binary that is both a POSIX script interpreter and a comfortable interactive shell (history, `Tab` completion, line editing), proven as Android's `/bin/sh`. Permissive license. Cons: upstream development is slow and depends on one maintainer, it is less familiar than bash, and a few behaviors differ from bash (scripts using bash-only syntax still fail).
5. **Hybrid: `dash` as `/bin/sh` for scripts, keep the own shell for interactive consoles** (installed under another name, e.g. `/bin/bsh`, and used by `tty*.conf` and the terminal): the Debian/Ubuntu split. Keeps the Phase 3 work and its interactive features, adds POSIX scripting for ~130 KB. Cons: two shells to maintain and document, and users who write scripts interactively get a different language at the prompt than in `#!/bin/sh` files.

## Decision

Option 2: GNU bash replaces the own shell. `/bin/bash` is the static `musl` build of bash 5.3 with its official patches, `/bin/sh` is a symlink to it, and the console services run `/bin/bash`. The project owner chose it for maximum compatibility and stated that size does not matter. The recommendation above (`mksh`, or the `dash` hybrid) was not taken.

GPLv3 does not require BrisaOS to use the same license: bash is shipped as a separate program next to the rest of the system ("aggregate" in GPLv3 section 5), not linked into BrisaOS code. The obligations apply to bash itself and are listed below.

## Consequences

- [`scripts/build-bash.sh`](../../scripts/build-bash.sh) downloads `bash-5.3.tar.gz` and patches `bash53-001`..`020` from `ftp.gnu.org`, verifies SHA-256 checksums (the pinned values were checked against the GNU keyring signatures), applies `scripts/patches/bash-*.patch`, and builds a static `musl` binary into `build/bash/`. CI caches it. Details are in [`docs/06`](../06-interactive-shell.md).
- One BrisaOS patch makes bash's `stderr` line-buffered. Readline 8.3 writes the prompt one character per `write()`, so console messages from daemons, the kernel or a background `compositor -v` could split `brisa> ` and break the serial tests. With the patch, each redisplay is one `write()`.
- `src/shell/`, its unit tests (`tests/test_shell_*.c`) and its build rules are removed. The shell's former built-ins that bash lacks become utilities in `src/utils/`: `env`, `reboot` and `poweroff`.
- `init` exports `SHELL=/bin/bash` (so the terminal app starts bash and reads `/etc/bash.bashrc`) and `LC_CTYPE=C.UTF-8` (so readline handles UTF-8 input on musl). The `brisa> ` prompt is set in `/etc/bash.bashrc`.
- `scripts/boot-test.sh` checks bash's messages and adds scripting checks (`if`, `for`, `while`, `case`, functions, `$(...)`, globbing, `env`, `/bin/sh` → `bash`, the license file).
- The initramfs grows by about 1.3 MB of binary.
- GPLv3 obligations for releases:
  - `/usr/share/licenses/bash/COPYING` ships in every image.
  - Each published image (14.10, 16.9) must provide or offer the exact corresponding source: the pinned tarball, the official patches and `scripts/patches/`.
  - 16.7 must list bash as GPLv3+.
  - If 14.3/14.5 lock the boot chain so that only signed images run on a "User Product", GPLv3 section 6 requires providing the Installation Information needed to run a modified bash. This must be considered when those tasks are designed.
