# Interactive Command Shell (`/bin/sh`)

This document explains how our `/init` process (`PID 1`) launches a separate interactive shell and how the shell handles commands.

## Process Architecture (`fork`, `execv`, `waitpid`)

Rather than embedding the command prompt inside `PID 1`, [`init/init.c`](../init/init.c) keeps system initialization separate from the interactive shell:

1. **`fork()`**: `PID 1` duplicates itself to create a child process.
2. **`execv("/bin/sh", argv)`**: The child process replaces its memory image with our compiled shell binary stored at `/bin/sh` inside the `initramfs`.
3. **`waitpid(pid, &status, 0)`**: `PID 1` waits for the shell to exit. If the user types `exit`, `init` catches the exit and spawns a fresh `/bin/sh` instance instead of exiting `PID 1` (which would cause a kernel panic).

---

## Packaging into `initramfs`

[`scripts/build-initramfs.sh`](../scripts/build-initramfs.sh) compiles both [`init/init.c`](../init/init.c) and [`src/shell/shell.c`](../src/shell/shell.c) statically, creates `/bin` inside the staging directory, and installs the shell at `/bin/sh` with mode `0755`.

---

## How the Shell Works ([`src/shell/shell.c`](../src/shell/shell.c))

The shell runs a classic **REPL** (*Read-Eval-Print Loop*):

1. Prints the `winlinux> ` prompt and calls `fflush(stdout)` so it appears immediately.
2. Reads a line from standard input via `fgets()`, stripping trailing `\r`/`\n` and leading whitespace.
3. Dispatches built-in commands:
   * **`help`**: Lists available commands.
   * **`clear`**: Sends ANSI escape sequences (`\033[2J\033[H`) to clear the console and reset the cursor to the top-left corner.
   * **`mem`**: Reads live memory metrics from `/proc/meminfo`.
   * **`reboot` / `poweroff`**: Calls `sync()` to flush buffers and `reboot(RB_AUTOBOOT)` / `reboot(RB_POWER_OFF)` from `<sys/reboot.h>` to cleanly restart or power down the machine.
   * **`exit`**: Breaks out of the loop and returns `0` (triggering `/init` to respawn the shell).
