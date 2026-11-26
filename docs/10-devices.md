# Devices and Hardware

This document describes how WinLinux discovers hardware and exposes it to user space: the device manager (`devd`), its rules, and the tests that cover hotplug.

---

## Device Manager (`devd`)

[`src/devd/devd.c`](../src/devd/devd.c) is a small daemon installed as `/sbin/devd` and started by `init` from [`etc/services.d/devd.conf`](../etc/services.d/devd.conf) (`restart=always`). It is WinLinux's own minimal replacement for `udev`/`mdev`, in line with [ADR 0004](decisions/0004-core-utilities.md).

### How it works

1. **Listens to kernel uevents.** It opens a `NETLINK_KOBJECT_UEVENT` socket bound to the kernel multicast group (with a 4 MiB receive buffer so the coldplug burst is not lost). Messages whose sender `nl_pid` is not `0` are ignored, so only the kernel can create devices.
2. **Coldplug.** After the socket is bound it walks `/sys/devices` and writes `add` to every `uevent` file. The kernel replays an `add` event for every device that existed before `devd` started; these synthetic events carry `SYNTH_UUID` and are processed silently.
3. **Handles each event** ([`src/devd/uevent.c`](../src/devd/uevent.c) parses `ACTION`, `DEVPATH`, `SUBSYSTEM`, `DEVNAME`, `DEVTYPE`, `MAJOR`/`MINOR`, `MODALIAS`):
   * **`add`** with a `DEVNAME`: creates `/dev/<DEVNAME>` with `mknod()` if `devtmpfs` has not already done it (parent directories included), applies the first matching rule (owner, mode, symlink) and, for block devices, creates `/dev/disk/by-label/<LABEL>` and `/dev/disk/by-uuid/<UUID>` links. Prints `[OK] devd: Added /dev/<name>` for real (non-coldplug) events.
   * **`remove`**: deletes the rule symlink and the `/dev/disk/by-*` links that point to the device, removes the node if it is still there, and prints `[OK] devd: Removed /dev/<name>`.

The kernel's `devtmpfs` (mounted on `/dev` by `init`) already creates and removes most nodes by itself; `devd` adds what `devtmpfs` cannot: permissions, symlinks, filesystem links and (see below) actions such as module loading and automounting.

### Filesystem identification

[`src/devd/blkprobe.c`](../src/devd/blkprobe.c) reads the superblock of a block device and recognises **ext2/3/4** (reusing `ext4_read_super_ids()` from [`init/rootdev.c`](../init/rootdev.c)) and **FAT12/16/32** (volume serial `XXXX-XXXX` and label from the boot sector; `NO NAME` counts as no label). Characters that are unsafe in a file name (`/`, spaces, control characters) are replaced with `_`, so a FAT label `MY STICK` becomes `/dev/disk/by-label/MY_STICK`.

### Rules (`/etc/devd.rules`)

[`etc/devd.rules`](../etc/devd.rules) has one rule per line (first match wins, `#` starts a comment):

```
<glob relative to /dev>  <uid>:<gid>  <octal mode>  [symlink relative to /dev]
rtc0        0:0  0644  rtc
input/*     0:0  0640
sd*         0:0  0660
```

The glob is matched with `fnmatch(FNM_PATHNAME)`, so `*` does not cross `/`. Symlinks must be relative and must not contain `..`. Until users and groups exist (Phase 12), all rules use `0:0`.

---

## Kernel headers for user space

Programs that talk to kernel interfaces (`devd`'s netlink socket, and later input, keyboard and RTC ioctls) need the kernel's UAPI headers (`linux/*.h`). `musl-gcc` does not search `/usr/include`, and adding it would mix in glibc's headers, so [`scripts/uapi-headers.sh`](../scripts/uapi-headers.sh) creates `build/uapi/` with symlinks to only `linux/`, `asm/` and `asm-generic/` from the host's `linux-libc-dev` package (installed with `build-essential`). Builds pass `-isystem build/uapi`.

---

## Tests

* [`tests/test_devd.c`](../tests/test_devd.c) (`make unit-test`): uevent parsing (including synthetic and `libudev` messages), rule parsing and matching, and ext4/FAT probing on synthetic images.
* [`scripts/test-hotplug.sh`](../scripts/test-hotplug.sh) (`make test`): boots with an empty QEMU xHCI controller, checks the `rtc` rule (symlink and `0644`), then uses the QEMU monitor (multiplexed on the serial console with `Ctrl-A c`) to `device_add` a USB disk and checks that `/dev/sda` (mode `0660`) and `/dev/disk/by-label/WLUSB` appear, then `device_del`s it and checks that both are gone.
* [`scripts/test-disk-boot.sh`](../scripts/test-disk-boot.sh) checks `/dev/disk/by-label/winlinux-root` after booting from disk.
