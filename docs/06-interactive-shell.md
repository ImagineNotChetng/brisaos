# Interactive Command Shell (`/bin/sh`)

This document explains how WinLinux's `/bin/sh` works: its architecture across `shell.c`, `parser.c`, `exec.c`, and `lineedit.c`, supported syntax, built-ins, job control, and script execution.

---

## Architecture and Packaging

[`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh) compiles the shell statically against `musl` ([ADR 0003](decisions/0003-c-library.md)) from four modules under [`src/shell/`](../src/shell/) and installs it as `/bin/sh` (`0755`):

| Module | Responsibility |
| :--- | :--- |
| [`shell.c`](../src/shell/shell.c) | Entry point (`-c`, script file, interactive REPL), built-in dispatch, command history, background job table |
| [`parser.h`](../src/shell/parser.h) / [`parser.c`](../src/shell/parser.c) | List splitting (`;`, `&`, `&&`, `||`), pipeline & redirection parsing, quoting/escapes, `$VAR` / `$?` / `$0..$9` / `$#` expansion |
| [`exec.h`](../src/shell/exec.h) / [`exec.c`](../src/shell/exec.c) | `PATH` lookup, `fork()` + `execve()`, pipelines (`pipe` + `dup2`), redirections, process groups, `tcsetpgrp()` |
| [`lineedit.h`](../src/shell/lineedit.h) / [`lineedit.c`](../src/shell/lineedit.c) | Raw-mode (`termios`) interactive editing, arrow keys, history navigation, `Tab` command & path completion |

PID 1 (`init`) supervises `/bin/sh` instances on `tty1`–`tty3` and `ttyS0` via `/etc/services.d/*.conf` (see [`docs/07`](07-init-services.md)).

---

## Parsing and Variable Expansion

1. **Command Lists (`sh_split_list`)**: splits input lines on unquoted `;`, `&`, `&&`, and `||` operators while respecting single quotes, double quotes, backslash escapes, and `#` comments. `&&` and `||` evaluate left-to-right with equal precedence.
2. **Pipelines & Redirections (`sh_parse_pipeline`)**: splits each segment on `|` and attaches `<` (stdin), `>` (stdout truncate), `>>` (stdout append), `2>` (stderr truncate), and `2>>` (stderr append).
3. **Tokenization & Expansion**:
   - Single quotes (`'...'`) preserve every character literally, including `$` and `\`.
   - Double quotes (`"..."`) preserve spaces and special operators while still expanding `$VAR`, `${VAR}`, `$?`, `$$`, `$0`–`$9`, `$#`, and honoring `\"`, `\\`, `\$`, `` \` ``.
   - Backslash (`\`) outside quotes escapes the following character.
   - Arguments and input lines grow dynamically without fixed-count limits.

---

## Execution, Pipelines, and Job Control

- **External Programs**: commands without `/` are resolved across `PATH` directories (checking `stat` and `X_OK`, returning `127` if missing or `126` if not executable). Children run via `fork()` + `execve()`. The exit code (or `128 + signal`) is stored in `$?`.
- **Single Built-ins vs Pipelines**: single built-ins run in-process (saving/restoring any redirected stdio file descriptors) so state changes (`cd`, `export`, `unset`, `exit`) persist. Built-ins appearing inside a multi-stage pipeline run in forked sub-stages.
- **Job Control Basics**:
  - Interactive shells ignore `SIGQUIT`, `SIGTSTP`, `SIGTTIN`, and `SIGTTOU`, and stay in their own foreground process group.
  - Each foreground pipeline runs in its own process group (`setpgid`) and receives TTY foreground control (`tcsetpgrp`) when interactive job control is active; `Ctrl+C` (`SIGINT`) terminates only the foreground process group and returns control to the prompt (`$?` = `130`).
  - Commands terminated by `&` launch in a background process group without waiting, print `[id] pid`, and are reaped non-blockingly (`waitpid(..., WNOHANG)`) before each prompt or via `jobs`/`fg`.

---

## Built-in Commands

| Built-in | Behavior |
| :--- | :--- |
| `help` | Lists shell built-ins and notes external `/bin` utilities |
| `cd [dir]` | Changes directory (`HOME` default, `cd -` swaps to `OLDPWD`), updates `PWD`/`OLDPWD` |
| `pwd` | Prints current working directory via `getcwd()` |
| `history [-c]` | Lists recorded commands (up to 256 entries) or clears history with `-c` |
| `jobs` / `fg [id]` | Lists active background jobs or waits on a job in the foreground |
| `export [K=V]` | Sets or displays exported environment variables |
| `unset <VAR>` | Removes environment variables |
| `env` | Prints the current environment |
| `reboot` / `poweroff` | Signals PID 1 (`SIGUSR2` / `SIGTERM`) and exits so `init` shuts down cleanly |
| `exit [code]` | Exits the shell with `code` (or `$?` if omitted) |

System utilities such as `ls`, `cat`, `free`, `uptime`, and `clear` live as standalone binaries in `/bin/` (see [`docs/08`](08-core-utilities.md)).

---

## Interactive Line Editing

When `stdin` is a TTY, `sh_readline_fd()` switches the terminal to raw mode (`ECHO` and `ICANON` disabled) and restores the original `termios` before executing commands:

- **Cursor & Editing**: `Left`/`Right` arrows, `Home`/`End` (`Ctrl+A`/`Ctrl+E`), `Backspace`, `Delete`, `Ctrl+K` (kill to end), `Ctrl+U` (kill to start), `Ctrl+L` (clear screen), `Ctrl+C` (cancel line), `Ctrl+D` (EOF on empty line). Input is UTF-8: non-ASCII characters (`ñ`, `é`, `€`) are accepted, and the cursor keys, `Backspace` and `Delete` move over or remove whole characters.
- **History**: `Up`/`Down` arrows walk command history while preserving an unsent draft line.
- **Tab Completion**: completes built-ins and executable names from `PATH` in command position (when no `/` is present), or filesystem paths otherwise (appending `/` to directories and completing longest common prefixes when multiple matches exist).

---

## Script Execution

- `sh script.sh [arg1 ...]` reads and executes commands from `script.sh`, setting `$0`, `$1`–`$9`, and `$#`.
- `sh -c "commands" [arg0 ...]` executes a command string directly.
- `#!` scripts (e.g. `#!/bin/sh`) execute directly via `execve()` using the kernel's `CONFIG_BINFMT_SCRIPT=y` support.

---

## Testing

Shell logic is verified at two levels on every `make test` run:
- Host unit tests: [`tests/test_shell_parser.c`](../tests/test_shell_parser.c), [`tests/test_shell_exec.c`](../tests/test_shell_exec.c), [`tests/test_shell_lineedit.c`](../tests/test_shell_lineedit.c).
- QEMU serial integration tests: [`scripts/boot-test.sh`](../scripts/boot-test.sh).
