# First User-Space Program (`/init` - PID 1)

This document explains how our operating system transitions from the Linux kernel into our first custom C program (`init/init.c`).

## What is `PID 1` (`init`)?

Once the Linux kernel finishes initializing the CPU, memory, and hardware drivers, it mounts the initial RAM filesystem (`initramfs`) and executes a single binary at `/init`. This program is assigned Process ID `1` (`PID 1`).

`PID 1` is special in Linux:
* It is the ancestor of every future process in the operating system.
* **It must never exit.** If `PID 1` returns or terminates, the Linux kernel immediately halts with `Kernel panic - not syncing: Attempted to kill init!`.

---

## Why Static Compilation (`-static`)?

Normally, C programs compiled on Linux are *dynamically linked*: they rely on external shared libraries (like `libc.so.6`) stored in `/lib` or `/lib64` on the root filesystem.

Because our minimal `initramfs` does not yet contain any shared libraries, we compile [`init/init.c`](../init/init.c) with the `-static` flag:

```bash
gcc -static -Wall -Wextra -O2 init/init.c -o build/init
```

This bundles the standard C library routines directly inside the `build/init` binary, allowing it to run completely standalone as soon as the kernel boots.

---

## Current Behavior

Our initial `/init` implementation:
1. Prints a boot confirmation banner along with `getpid()` (confirming it is running as `PID 1`).
2. Calls `fflush(stdout)` so output appears immediately on the console.
3. Enters an infinite `sleep(1)` loop to keep the system alive while consuming virtually `0%` CPU.
