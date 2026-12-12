# Command Shell (`/bin/bash`, `/bin/sh`)

BrisaOS ships GNU bash as its only shell ([ADR 0019](decisions/0019-system-shell.md)). It replaced the project's own Phase 3 shell, which had no control flow, functions, globbing or command substitution, so third-party POSIX scripts could not run. This document covers how bash is built, installed and configured, and how it is tested.

---

## Build and Packaging

[`scripts/build-bash.sh`](../scripts/build-bash.sh) builds bash once into `build/bash/` and is skipped while `build/bash/bash` exists (delete `build/bash/` to rebuild after changing the script or a patch):

1. Downloads the pinned `bash-5.3.tar.gz` and the official patches `bash53-001` to `bash53-020` from `ftp.gnu.org`, and verifies the SHA-256 of the tarball and of the concatenated patches. The pinned values were checked against the GNU keyring signatures when they were added.
2. Applies the official patches (`-p0`), then the BrisaOS patches in [`scripts/patches/bash-*.patch`](../scripts/patches/) (`-p1`).
3. Configures with `musl-gcc`, `--enable-static-link --without-bash-malloc --disable-nls`, and `-DSYS_BASHRC="/etc/bash.bashrc"`. Without curses, bash uses its bundled termcap and readline.
4. Installs the stripped static binary (~1.4 MB) and the license text (`COPYING`) into `build/bash/`.

[`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh) and [`scripts/build-disk.sh`](../scripts/build-disk.sh) install:

| Path | Contents |
| :--- | :--- |
| `/bin/bash` | The static bash binary (`0755`) |
| `/bin/sh` | Symlink to `bash`. Invoked as `sh`, bash runs in POSIX mode, which scripts with `#!/bin/sh` expect |
| `/etc/bash.bashrc` | System-wide settings read by every interactive bash (from [`etc/bash.bashrc`](../etc/bash.bashrc)): the `brisa> ` prompt |
| `/usr/share/licenses/bash/COPYING` | The GPLv3 license text, which must ship with the binary |

CI caches `build/bash/` and `~/.cache/brisa-bash` keyed on the build script and its patches.

### BrisaOS patch: line-buffered `stderr`

Bash's readline 8.3 draws the prompt and the edited line one character per `write()` on `stderr`, which is unbuffered. On a console shared with daemon and kernel messages (`ttyS0`, `tty1`), those messages could land between the characters and split `brisa> `. [`bash-stderr-linebuf.patch`](../scripts/patches/bash-stderr-linebuf.patch) makes `stderr` line-buffered at the start of `main()`. Readline ends every redisplay with `fflush()`, so each prompt is now a single `write()`. Bash's own error messages still appear at each newline, and the places where bash prints a prompt without a newline (`read -p`, `select`) already call `fflush(stderr)`.

---

## Sessions and Environment

- PID 1 supervises `/bin/bash` on `tty1`–`tty3` and `ttyS0` (`exec=/bin/bash` in [`etc/services.d/tty*.conf`](../etc/services.d/)). The `init` fallback without service units still runs `/bin/sh`, now bash in POSIX mode (see [`docs/07`](07-init-services.md)).
- `init` exports `SHELL=/bin/bash`, so the terminal app (`bterm`) starts bash and reads `/etc/bash.bashrc`. It also exports `LC_CTYPE=C.UTF-8`, so readline treats input such as `ñ` or `é` as UTF-8 characters (musl's default `C` locale is byte-based). `LC_CTYPE` only affects character handling: the UI language still comes from `LANG`/`LC_MESSAGES` (see [`docs/14`](14-ui-toolkit.md)).
- Interactive non-login shells read `/etc/bash.bashrc` and then `~/.bashrc`. When invoked as `sh` (for example `havoc /bin/sh`), bash follows POSIX rules and reads only `$ENV`, so it shows bash's default prompt instead of `brisa> `.

---

## Features

All of GNU bash, including the features the previous shell lacked:

- Control flow (`if`, `for`, `while`, `case`), functions, arithmetic `$((...))`, command substitution `$(...)`, globbing (`*.txt`), here-documents.
- Readline line editing (arrows, `Home`/`End`, `Ctrl+A`/`Ctrl+E`, `Ctrl+K`, `Ctrl+U`, `Ctrl+L`), history (`Up`/`Down`, `history`) and `Tab` completion of commands and paths.
- Job control: `Ctrl+C` interrupts only the foreground job, `&` starts background jobs, plus `jobs`, `fg` and `bg`.
- Scripts: `sh script.sh`, `bash -c`, and `#!` scripts through the kernel's `CONFIG_BINFMT_SCRIPT=y`.
- `help` lists bash's built-ins.

Commands that were built into the previous shell and are not bash built-ins are standalone utilities: `env`, `reboot` and `poweroff` (see [`docs/08`](08-core-utilities.md)).

---

## Testing

[`scripts/boot-test.sh`](../scripts/boot-test.sh) checks bash over the serial console on every `make test` run:
- the prompt, `help`, `$BASH_VERSION`, quoting, variables, pipes, redirections, `;`/`&&`/`||`, background jobs, `Ctrl+C`, history navigation, line editing, and `Tab` completion;
- scripting: `if`, `for`, `while`, `case`, functions, `$(...)`, globbing, `sh script.sh`, `#!/bin/sh` and `sh -c`;
- packaging: `/bin/sh` is a link to `bash`, the license file, and the `env`, `reboot` and `poweroff` utilities.

[`scripts/test-keymap.sh`](../scripts/test-keymap.sh) types `ñé` on `tty1` through bash, and [`scripts/test-consoles.sh`](../scripts/test-consoles.sh) checks that each console runs its own bash session.
