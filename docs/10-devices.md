# Devices and Hardware

This document describes how WinLinux discovers hardware and exposes it to user space (roadmap Phase 5, milestone `v0.6`): the device manager `devd`, kernel modules, input devices, the clock and time zones, console keyboard layouts and USB storage.

## Overview

| Component | Installed as | Configuration | Section |
| :--- | :--- | :--- | :--- |
| Device manager | `/sbin/devd` (service `devd`) | `/etc/devd.rules` | [Device Manager](#device-manager-devd) |
| Module loader | `/sbin/modprobe`, `/bin/lsmod` | `/lib/modules/<release>/` | [Kernel Modules](#kernel-modules) |
| USB automount | part of `devd` | mounts under `/media` | [USB Storage](#usb-storage-automount) |
| Input listing | `/bin/lsinput` | none | [Input Devices](#input-devices) |
| Clock from RTC | part of `init` | none (RTC kept in UTC) | [Time and Time Zones](#time-and-time-zones) |
| Time zone | `musl` + `/usr/share/zoneinfo` | `/etc/localtime` | [Time and Time Zones](#time-and-time-zones) |
| Keyboard layout | `/bin/loadkeys` (service `keymap`) | `/etc/keymap`, `/usr/share/keymaps/*.map` | [Keyboard Layouts](#keyboard-layouts-text-console) |

What happens at boot, in order:

1. The kernel probes built-in drivers and creates the first nodes in `devtmpfs`; x86 also initialises the clock from the CMOS RTC.
2. `init` mounts `/dev`, sets the system clock from `/dev/rtc0` and later starts its services in name order: `devd`, `keymap`, then the consoles.
3. `devd` binds its uevent socket and runs **coldplug**: every existing device is replayed as an `add` event, so it gets the same treatment as a hot-plugged one: its driver module is loaded by `MODALIAS` (e.g. `e1000` for QEMU's network card), its permissions and symlinks are applied, and a USB stick already plugged in is mounted.
4. `keymap` loads the layout from `/etc/keymap` and exits.

After boot, plugging or unplugging hardware produces new kernel uevents that `devd` handles the same way, printing `[OK] devd: Added ...` / `Removed ...` / `Mounted ...` / `Unmounted ...` on the console.

---

## Device Manager (`devd`)

[`src/devd/devd.c`](../src/devd/devd.c) is a small daemon installed as `/sbin/devd` and started by `init` from [`etc/services.d/devd.conf`](../etc/services.d/devd.conf) (`restart=always`). It is WinLinux's own minimal replacement for `udev`/`mdev`, in line with [ADR 0004](decisions/0004-core-utilities.md).

### How it works

1. **Listens to kernel uevents.** It opens a `NETLINK_KOBJECT_UEVENT` socket bound to the kernel multicast group (with a 4 MiB receive buffer so the coldplug burst is not lost). Messages whose sender `nl_pid` is not `0` are ignored, so only the kernel can create devices.
2. **Coldplug.** After the socket is bound it walks `/sys/devices` and writes `add` to every `uevent` file. The kernel replays an `add` event for every device that existed before `devd` started; these synthetic events carry `SYNTH_UUID` and are processed silently.
3. **Handles each event** ([`src/devd/uevent.c`](../src/devd/uevent.c) parses `ACTION`, `DEVPATH`, `SUBSYSTEM`, `DEVNAME`, `DEVTYPE`, `MAJOR`/`MINOR`, `MODALIAS`):
   * **`add`** with a `DEVNAME`: creates `/dev/<DEVNAME>` with `mknod()` if `devtmpfs` has not already done it (parent directories included), applies the first matching rule (owner, mode, symlink) and, for block devices, creates `/dev/disk/by-label/<LABEL>` and `/dev/disk/by-uuid/<UUID>` links. Prints `[OK] devd: Added /dev/<name>` for real (non-coldplug) events.
   * **`remove`**: deletes the rule symlink and the `/dev/disk/by-*` links that point to the device, removes the node if it is still there, and prints `[OK] devd: Removed /dev/<name>`.

For block devices, `add` also identifies the filesystem and, for removable drives, mounts it (see [USB Storage](#usb-storage-automount)); `remove` unmounts it first.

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

This took `bzImage` from 14,566,400 to 11,420,672 bytes; trimming unused options (task 5.7) brought it to 9,491,456 (see [`docs/02`](02-kernel-build.md#size-and-boot-time)).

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

## USB Storage (Automount)

When a block device appears (hot-plugged, or already present at boot and replayed by coldplug) and holds an ext2/3/4 or FAT filesystem, `devd` mounts it if it is **removable**: its `DEVPATH` is below a USB controller (`/usb` in the path), or the disk's sysfs `removable` attribute is `1`. Internal disks (VirtIO, SATA, NVMe) are never automounted; they belong in `/etc/fstab`.

* **Mount point:** `/media/<LABEL>` (label sanitised as for `/dev/disk/by-label`), or `/media/<device>` (e.g. `/media/sdb1`) when the filesystem has no label or another drive with the same label is already mounted there. `devd` creates the directory.
* **Options:** `nosuid,nodev` (programs on a stick cannot gain privileges or expose device nodes); FAT is mounted with `utf8` so non-ASCII file names work.
* **Log:** `[OK] devd: Mounted /dev/sda on /media/WLUSB (ext4)`.
* **Removal:** on the `remove` event, every `/media/...` mount of that device is detached (`umount2(MNT_DETACH)`, since the device is already gone), its directory is removed and `[OK] devd: Unmounted /media/WLUSB` is printed. On `poweroff`, `init` unmounts `/media` mounts like any other.

Both whole-disk filesystems (a "superfloppy" stick) and partitioned sticks work: each partition is a separate block device with its own `add` event. There is no filesystem check before mounting a removable drive yet, and NTFS/exFAT are not supported by the kernel configuration.

---

## Input Devices

The kernel exposes every keyboard, mouse, touchpad, touchscreen and joystick as an **evdev** node `/dev/input/eventN` (`CONFIG_INPUT_EVDEV`); `devd` sets them to `0640` (`input/*` rule). [`src/utils/lsinput.c`](../src/utils/lsinput.c) (`lsinput [DIR]`, default `/dev/input`) opens each `event*` node, reads its name (`EVIOCGNAME`) and capability bitmaps (`EVIOCGBIT` for event types, keys, relative and absolute axes; `EVIOCGPROP` for properties) and prints one line per device:

```
DEVICE               TYPE         NAME                                 CAPABILITIES
/dev/input/event1    keyboard     AT Translated Set 2 keyboard         KEY MSC LED REP (keys=152 rel=0 abs=0)
/dev/input/event2    mouse        ImExPS/2 Generic Explorer Mouse      KEY REL (keys=5 rel=4 abs=0)
/dev/input/event3    mouse        QEMU QEMU USB Mouse                  KEY REL MSC (keys=5 rel=4 abs=0)
```

The type comes from `input_classify()` in [`src/utils/input_class.h`](../src/utils/input_class.h), the same approach as udev's `input_id` (a device can have several types, e.g. `keyboard,mouse`):

| Type | Capabilities |
| :--- | :--- |
| `keyboard` | `EV_KEY` with `KEY_Q`, `KEY_A`, `KEY_Z`, `KEY_SPACE` and `KEY_ENTER` |
| `mouse` | `REL_X` + `REL_Y` + `BTN_LEFT`, or an absolute pointer (`ABS_X` + `ABS_Y` + `BTN_LEFT`, e.g. QEMU's `usb-tablet`) |
| `touchpad` | `ABS_X` + `ABS_Y` + `BTN_TOOL_FINGER`, without `INPUT_PROP_DIRECT` |
| `touchscreen` | `ABS_X` + `ABS_Y` + `BTN_TOUCH` (direct touch) |
| `tablet` | `ABS_X` + `ABS_Y` + `BTN_TOOL_PEN` or `BTN_STYLUS` |
| `joystick` | `ABS_X` + `ABS_Y` + `BTN_TRIGGER` or `BTN_A` |
| `other` | anything else (e.g. the ACPI power button) |

The future compositor (Phase 8) will use the same classification to pick its input devices.

---

## Time and Time Zones

### Hardware clock

The PC's real-time clock (CMOS RTC, driver `rtc_cmos`) is exposed as `/dev/rtc0` (and the `/dev/rtc` symlink from `devd`'s rules). WinLinux keeps the RTC in **UTC**, like other Linux systems (a Windows dual-boot that keeps it in local time is not supported yet).

Right after `/dev` is mounted, `init` calls `rtc_set_system_clock()` from [`init/rtc.c`](../init/rtc.c): it reads the RTC with the `RTC_RD_TIME` ioctl, validates every field and converts it with `timegm()` (`rtc_to_epoch()`; an impossible date such as February 30th or a year before 1970 is rejected instead of setting a bogus clock), then sets `CLOCK_REALTIME`. The result is logged:

```
[OK] System clock set from RTC: 2031-06-15 10:00:01 UTC
```

On x86 the kernel already initialises the clock from the CMOS RTC early in boot; doing it in `init` makes the clock correct on any RTC driver, and gives one log line to check. Writing the clock back to the RTC (after network time synchronisation) is left for Phase 12.

### Time zones

`musl` reads the local time zone from `/etc/localtime` (a TZif file) unless the `TZ` environment variable is set. [`scripts/install-zoneinfo.sh`](../scripts/install-zoneinfo.sh), run by both `make` and `make disk`, copies a curated list of ~25 zones (UTC and the main zones of Latin America, Spain, the US, Europe and Asia) from the build host's `tzdata` package into `/usr/share/zoneinfo/` and makes `/etc/localtime` a symlink to `UTC`. To change the zone:

```bash
ln -sf /usr/share/zoneinfo/America/Argentina/Buenos_Aires /etc/localtime
date            # e.g. "Sun Jun 15 07:00:01 -03 2031"
```

On a disk boot the change persists. `date -u` always prints UTC.

---

## Keyboard Layouts (Text Console)

The kernel translates key presses on the virtual terminals (`tty1`–`tty3`) through a keymap table shared by all VTs; its built-in default is US. [`src/utils/loadkeys.c`](../src/utils/loadkeys.c) replaces the printable keys of that table with the `KDSKBENT` ioctl on `/dev/tty0`:

```bash
loadkeys es        # loads /usr/share/keymaps/es.map
loadkeys           # loads the layout named in /etc/keymap
loadkeys -d 39     # prints the current entry of keycode 39: "39 ñ Ñ none"
loadkeys -t FILE   # checks a keymap file and prints it without loading it
```

At boot the one-shot service [`etc/services.d/keymap.conf`](../etc/services.d/keymap.conf) (`restart=never`) runs `loadkeys`, which loads the layout named in [`etc/keymap`](../etc/keymap) (default `us`) and prints `[OK] Loaded keymap 'us' (48 keys)`. To make Spanish the default, write `es` (or `latam`) to `/etc/keymap`; on a disk boot this persists. The layout affects the VTs only, not the serial console.

### Keymap files

The layouts live in [`share/keymaps/`](../share/keymaps/) and are installed to `/usr/share/keymaps/`: `us.map` (US QWERTY), `es.map` (Spain) and `latam.map` (Latin America). Each line is `<keycode> <plain> <shift> <altgr>` (Linux keycodes, e.g. `39` is the key right of `L`); `#` starts a comment line. A symbol is:

| Symbol | Meaning | Stored as |
| :--- | :--- | :--- |
| One character (`a`, `ñ`, `@`, `€`) or `U+XXXX` | Types that character | Letters (ASCII and Latin-1, e.g. `ñ`, `ç`): `KT_LETTER`, so Caps Lock applies; other Latin-1: `KT_LATIN`; above Latin-1 (`€`): the Unicode code point |
| `dead_grave`, `dead_acute`, `dead_circumflex`, `dead_tilde`, `dead_diaeresis`, `dead_cedilla` | Accent that combines with the next key (`´` then `e` = `é`) using the kernel's default accent table | `KT_DEAD` |
| `none` | Nothing | `K_HOLE` |

Each map defines all 48 printable keys, so loading one layout fully replaces the previous one (Escape, Enter, function keys, Ctrl and Alt combinations keep the kernel defaults). Characters between U+0100 and U+0FFF cannot be stored (the kernel would read them as other key types) and are rejected.

The VTs run in UTF-8 mode, so these characters reach programs as UTF-8; the shell's line editor accepts and edits them as whole characters (see [BUG-007](../BUGS.md)).

---

## Known Limitations and Future Work

* **Permissions:** all device rules use `root:root` until users and groups exist (Phase 12); then `input/*` and `sd*` can go to groups such as `input` and `disk`.
* **Network interfaces** appear as uevents too, but `devd` does not configure them; that is the network manager's job (Phase 6).
* **Removable drives** are mounted without a filesystem check and only ext2/3/4 and FAT are recognised (no exFAT or NTFS). There is no "safely remove" command yet: unplugging detaches the mount lazily, so unsynced writes can be lost.
* **Keyboard layouts** apply to the text consoles only; the graphical session (Phase 8) will handle layouts itself.
* **Clock:** the RTC is read at boot but never written back; this matters once network time exists (Phase 12).
* Modules are loaded only by `MODALIAS` or by name; there is no blacklist or option file (`/etc/modprobe.d`) yet.

---

## Kernel Headers for User Space

Programs that talk to kernel interfaces (`devd`'s netlink socket, and later input, keyboard and RTC ioctls) need the kernel's UAPI headers (`linux/*.h`). `musl-gcc` does not search `/usr/include`, and adding it would mix in glibc's headers, so [`scripts/uapi-headers.sh`](../scripts/uapi-headers.sh) creates `build/uapi/` with symlinks to only `linux/`, `asm/` and `asm-generic/` from the host's `linux-libc-dev` package (installed with `build-essential`). Builds pass `-isystem build/uapi`.

---

## Tests

* [`tests/test_devd.c`](../tests/test_devd.c) (`make unit-test`): uevent parsing (including synthetic and `libudev` messages), rule parsing and matching, and ext4/FAT probing on synthetic images.
* [`tests/test_input.c`](../tests/test_input.c) (`make unit-test`): classification of synthetic keyboards, mice, absolute pointers, touchpads, touchscreens, pen tablets, gamepads and a power button (QEMU cannot emulate a touchpad, so this is where touchpads are tested).
* [`tests/test_utils.c`](../tests/test_utils.c) (`make unit-test`): `modprobe -n -d` on a fake module tree: name and alias resolution, dependency order, built-in and missing modules.
* [`scripts/test-hotplug.sh`](../scripts/test-hotplug.sh) (`make test`): boots with an empty QEMU xHCI controller, checks the `rtc` rule (symlink and `0644`), that `e1000` was autoloaded at boot and that `lsinput` lists the PS/2 keyboard and mouse; it hot-adds and removes a USB mouse (listed as `mouse`), then uses the QEMU monitor (multiplexed on the serial console with `Ctrl-A c`) to `device_add` a USB disk and checks that `usb_storage` is autoloaded, `/dev/sda` (mode `0660`) and `/dev/disk/by-label/WLUSB` appear and the ext4 filesystem is mounted on `/media/WLUSB` (`nosuid,nodev`, file readable); it adds a second, MBR-partitioned FAT32 stick and writes a file to `/media/WLFAT`; then `device_del`s both and checks that the mounts, mount points, nodes and links are gone.
* [`tests/test_utils.c`](../tests/test_utils.c) (`make unit-test`): `loadkeys -t` parses the three layouts (48 keys each, `ñ`, `€`, dead keys, AltGr symbols) and rejects a malformed file.
* [`scripts/test-keymap.sh`](../scripts/test-keymap.sh) (`make test`): checks the boot-time `us` layout, loads `es`, `latam` and `us` and reads the kernel table back with `loadkeys -d`, and types real key presses into `tty1` with the QEMU monitor's `sendkey`: with `es`, `echo ñé > /tmp/k` (including a dead acute accent) writes `ñé`; with `latam`, `AltGr+Q` types `@`.
* [`tests/test_init_logic.c`](../tests/test_init_logic.c) (`make unit-test`): `rtc_to_epoch()` conversion, leap days and rejected out-of-range readings.
* [`scripts/test-time.sh`](../scripts/test-time.sh) (`make test`): boots with QEMU's RTC at `2031-06-15T10:00:00` UTC and checks the `init` log line, `date -u`, the default `UTC` zone, and local time after pointing `/etc/localtime` at `Europe/Madrid` (`12:CEST`) and `America/Argentina/Buenos_Aires` (`07`, `-0300`).
* [`scripts/boot-test.sh`](../scripts/boot-test.sh): `modprobe 8139too` loads a module by hand, and an unknown module is reported (`e1000` coldplug autoloading is covered by `test-hotplug.sh`, since `run-qemu.sh` uses built-in `virtio-net-pci`).
* [`scripts/test-disk-boot.sh`](../scripts/test-disk-boot.sh) checks `/dev/disk/by-label/winlinux-root` after booting from disk, and on the second boot a FAT stick attached before power-on is automounted on `/media/BOOTUSB`.
