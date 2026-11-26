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

## Kernel Modules

### What is a module

Drivers that are needed to boot and reach the root filesystem stay **built into** `bzImage` (VirtIO, AHCI/SATA, ext4, FAT, xHCI/EHCI USB host controllers, HID/USB keyboards and mice, PS/2, the console and display drivers used in QEMU). Drivers for hardware that may be absent or plugged in later are built as **modules** (`=m` in [`kernel/minimal.config`](../kernel/minimal.config)):

| Area | Modules |
| :--- | :--- |
| USB storage and printers | `usb-storage`, `uas`, `usblp` |
| Physical Ethernet NICs | `e100`, `e1000`, `e1000e`, `tg3`, `sky2`, `forcedeth`, `8139too`, `r8169` |
| Intel graphics | `i915` (and the DRM display helpers only it uses) |
| Sound | the whole ALSA stack (`snd`, `snd-pcm`, `snd-hda-intel`, ...) |
| Wi-Fi stack | `cfg80211`, `mac80211` |

This took `bzImage` from 14,566,400 to 11,420,672 bytes.

Modules are compressed with XZ (`CONFIG_MODULE_COMPRESS_XZ`) and the kernel decompresses them itself (`CONFIG_MODULE_DECOMPRESS`): the whole tree is about 3 MiB instead of 19 MiB. `make kernel` installs them into `build/modules/<release>/` (via `modules_install`, which also runs the host's `depmod` to generate `modules.dep` and `modules.alias`); `make` and `make disk` copy `kernel/`, `modules.dep`, `modules.alias` and `modules.builtin` to `/lib/modules/<release>/`.

### `modprobe`

[`src/utils/modprobe.c`](../src/utils/modprobe.c) (`/sbin/modprobe`, also the kernel's `CONFIG_MODPROBE_PATH` for its own `request_module()` calls) loads a module by **name** or by **alias**:

1. Names are normalised (`-` and `_` are equivalent). If the name is in `modules.dep`, it is loaded; if it is in `modules.builtin`, there is nothing to do.
2. Otherwise the argument is matched with `fnmatch()` against every pattern in `modules.alias` (e.g. `usb:v*p*d*dc*dsc*dp*ic08isc06ip50in*` → `usb_storage`), and every matching module is loaded.
3. Loading a module first loads, recursively, each dependency listed on its `modules.dep` line, then calls `finit_module()` (with `MODULE_INIT_COMPRESSED_FILE` for `.ko.xz`). Modules already present in `/sys/module/<name>` are skipped.

Options: `-q` (no "not found" message), `-v` (print each loaded module), `-n` (dry run: print `insmod <path>` lines instead of loading), `-d MODDIR` (use another module directory instead of `/lib/modules/$(uname -r)`; used by the unit test). `lsmod` lists loaded modules.

### Autoloading

For every `add` uevent that carries `MODALIAS` and whose device has no driver yet (`/sys<DEVPATH>/driver` missing), `devd` runs `/sbin/modprobe -q -- <MODALIAS>` and waits for it. Because coldplug replays all devices, this also loads drivers for hardware present at boot: in QEMU, `e1000` is loaded for the default network card. When a USB disk is hot-plugged, its USB interface's alias loads `usb_storage`, which then makes the kernel create `/dev/sda`.

---

## Kernel headers for user space

Programs that talk to kernel interfaces (`devd`'s netlink socket, and later input, keyboard and RTC ioctls) need the kernel's UAPI headers (`linux/*.h`). `musl-gcc` does not search `/usr/include`, and adding it would mix in glibc's headers, so [`scripts/uapi-headers.sh`](../scripts/uapi-headers.sh) creates `build/uapi/` with symlinks to only `linux/`, `asm/` and `asm-generic/` from the host's `linux-libc-dev` package (installed with `build-essential`). Builds pass `-isystem build/uapi`.

---

## Tests

* [`tests/test_devd.c`](../tests/test_devd.c) (`make unit-test`): uevent parsing (including synthetic and `libudev` messages), rule parsing and matching, and ext4/FAT probing on synthetic images.
* [`tests/test_utils.c`](../tests/test_utils.c) (`make unit-test`): `modprobe -n -d` on a fake module tree: name and alias resolution, dependency order, built-in and missing modules.
* [`scripts/test-hotplug.sh`](../scripts/test-hotplug.sh) (`make test`): boots with an empty QEMU xHCI controller, checks the `rtc` rule (symlink and `0644`) and that `e1000` was autoloaded at boot, then uses the QEMU monitor (multiplexed on the serial console with `Ctrl-A c`) to `device_add` a USB disk and checks that `usb_storage` is autoloaded and `/dev/sda` (mode `0660`) and `/dev/disk/by-label/WLUSB` appear, then `device_del`s it and checks that both are gone.
* [`scripts/boot-test.sh`](../scripts/boot-test.sh): `lsmod` shows `e1000`, `modprobe 8139too` loads a module by hand, and an unknown module is reported.
* [`scripts/test-disk-boot.sh`](../scripts/test-disk-boot.sh) checks `/dev/disk/by-label/winlinux-root` after booting from disk.
