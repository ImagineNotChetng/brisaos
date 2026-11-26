#ifndef WINLINUX_UEVENT_H
#define WINLINUX_UEVENT_H

#include <stddef.h>

/* One kernel uevent (netlink NETLINK_KOBJECT_UEVENT message) with the fields devd uses. */
struct uevent {
    char action[16];
    char devpath[256];
    char subsystem[64];
    char devname[128];
    char devtype[32];
    char modalias[256];
    int major;     /* -1 if absent */
    int minor;     /* -1 if absent */
    int synthetic; /* 1 if SYNTH_UUID is present (coldplug event written to a sysfs uevent file) */
};

/* Parses a raw kernel uevent message ("action@devpath\0KEY=VALUE\0...").
 * Returns 0 on success, -1 if the message is not a kernel uevent or lacks ACTION/DEVPATH.
 */
int uevent_parse(const char *buf, size_t len, struct uevent *ev);

#endif
