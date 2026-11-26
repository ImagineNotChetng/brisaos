#define _GNU_SOURCE

#include "blkprobe.h"
#include "rules.h"
#include "uevent.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

#define RULES_PATH "/etc/devd.rules"
#define MODPROBE_PATH "/sbin/modprobe"
#define DISK_ID_DIRS_COUNT 2

static const char *const disk_id_dirs[DISK_ID_DIRS_COUNT] = {
    "/dev/disk/by-label",
    "/dev/disk/by-uuid",
};

static struct dev_rule rules[RULES_MAX];
static size_t rule_count = 0;

/* Creates every missing parent directory of path (like mkdir -p of dirname). */
static void mkdir_parents(const char *path) {
    char buf[256];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(buf, 0755) < 0 && errno != EEXIST) {
                printf("[ERR] devd: mkdir %s failed: %s\n", buf, strerror(errno));
            }
            *p = '/';
        }
    }
}

/* Builds the relative symlink target from /dev/<link> to /dev/<devname>. */
static void relative_target(const char *link, const char *devname, char *out, size_t out_sz) {
    size_t pos = 0;
    out[0] = '\0';
    for (const char *p = link; *p != '\0'; p++) {
        if (*p == '/' && pos + 3 < out_sz) {
            memcpy(out + pos, "../", 3);
            pos += 3;
            out[pos] = '\0';
        }
    }
    snprintf(out + pos, out_sz - pos, "%s", devname);
}

/* Creates or replaces symlink linkpath -> target. */
static void make_symlink(const char *target, const char *linkpath) {
    mkdir_parents(linkpath);
    unlink(linkpath);
    if (symlink(target, linkpath) < 0) {
        printf("[ERR] devd: symlink %s -> %s failed: %s\n", linkpath, target, strerror(errno));
    }
}

/* Removes linkpath only if it is a symlink pointing to target. */
static void remove_symlink_if(const char *linkpath, const char *target) {
    char cur[256];
    ssize_t n = readlink(linkpath, cur, sizeof(cur) - 1);
    if (n < 0) {
        return;
    }
    cur[n] = '\0';
    if (strcmp(cur, target) == 0) {
        unlink(linkpath);
    }
}

/* Creates the device node when devtmpfs has not (e.g. /dev is a plain tmpfs). */
static void ensure_node(const struct uevent *ev, const char *path) {
    struct stat st;
    if (lstat(path, &st) == 0 || ev->major < 0 || ev->minor < 0) {
        return;
    }
    mkdir_parents(path);
    mode_t type = strcmp(ev->subsystem, "block") == 0 ? S_IFBLK : S_IFCHR;
    if (mknod(path, type | 0600, makedev((unsigned)ev->major, (unsigned)ev->minor)) < 0 &&
        errno != EEXIST) {
        printf("[ERR] devd: mknod %s failed: %s\n", path, strerror(errno));
    }
}

/* Applies owner, mode and optional symlink from the first matching rule. */
static void apply_rule(const char *devname, const char *path) {
    const struct dev_rule *r = rules_match(rules, rule_count, devname);
    if (!r) {
        return;
    }
    if (chown(path, r->uid, r->gid) < 0) {
        printf("[ERR] devd: chown %s failed: %s\n", path, strerror(errno));
    }
    if (chmod(path, r->mode) < 0) {
        printf("[ERR] devd: chmod %s failed: %s\n", path, strerror(errno));
    }
    if (r->symlink[0] != '\0') {
        char linkpath[128], target[192];
        snprintf(linkpath, sizeof(linkpath), "/dev/%s", r->symlink);
        relative_target(r->symlink, devname, target, sizeof(target));
        make_symlink(target, linkpath);
    }
}

/* Adds /dev/disk/by-label and by-uuid links for a block device holding a known filesystem. */
static void link_disk_ids(const char *devname, const char *path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return;
    }
    struct blk_info info;
    int found = blkprobe_fd(fd, &info);
    close(fd);
    if (found < 0) {
        return;
    }

    char target[160], linkpath[192], name[64];
    snprintf(target, sizeof(target), "../../%s", devname);
    if (blkprobe_safe_name(info.label, name, sizeof(name)) > 0) {
        snprintf(linkpath, sizeof(linkpath), "%s/%s", disk_id_dirs[0], name);
        make_symlink(target, linkpath);
    }
    if (blkprobe_safe_name(info.uuid, name, sizeof(name)) > 0) {
        snprintf(linkpath, sizeof(linkpath), "%s/%s", disk_id_dirs[1], name);
        make_symlink(target, linkpath);
    }
}

/* Removes all /dev/disk/by-* links pointing to devname. */
static void unlink_disk_ids(const char *devname) {
    char target[160];
    snprintf(target, sizeof(target), "../../%s", devname);
    for (int i = 0; i < DISK_ID_DIRS_COUNT; i++) {
        DIR *d = opendir(disk_id_dirs[i]);
        if (!d) {
            continue;
        }
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            char linkpath[384];
            snprintf(linkpath, sizeof(linkpath), "%s/%s", disk_id_dirs[i], ent->d_name);
            remove_symlink_if(linkpath, target);
        }
        closedir(d);
    }
}

/* Runs "modprobe -q <MODALIAS>" for a device that has no driver bound yet. */
static void load_modalias(const struct uevent *ev) {
    char driver[300];
    snprintf(driver, sizeof(driver), "/sys%s/driver", ev->devpath);
    if (access(driver, F_OK) == 0) {
        return;
    }
    pid_t pid = fork();
    if (pid < 0) {
        printf("[ERR] devd: fork for modprobe failed: %s\n", strerror(errno));
        return;
    }
    if (pid == 0) {
        execl(MODPROBE_PATH, "modprobe", "-q", "--", ev->modalias, (char *)NULL);
        _exit(127);
    }
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
    }
}

/* Handles an "add" uevent: driver module, device node, permissions and symlinks. */
static void handle_add(const struct uevent *ev) {
    if (ev->modalias[0] != '\0') {
        load_modalias(ev);
    }
    if (ev->devname[0] == '\0') {
        return;
    }
    char path[160];
    snprintf(path, sizeof(path), "/dev/%s", ev->devname);
    ensure_node(ev, path);
    apply_rule(ev->devname, path);
    if (strcmp(ev->subsystem, "block") == 0) {
        link_disk_ids(ev->devname, path);
    }
    if (!ev->synthetic) {
        printf("[OK] devd: Added %s\n", path);
    }
}

/* Handles a "remove" uevent: drops symlinks and any node devtmpfs left behind. */
static void handle_remove(const struct uevent *ev) {
    if (ev->devname[0] == '\0') {
        return;
    }
    char path[160];
    snprintf(path, sizeof(path), "/dev/%s", ev->devname);

    const struct dev_rule *r = rules_match(rules, rule_count, ev->devname);
    if (r && r->symlink[0] != '\0') {
        char linkpath[128], target[192];
        snprintf(linkpath, sizeof(linkpath), "/dev/%s", r->symlink);
        relative_target(r->symlink, ev->devname, target, sizeof(target));
        remove_symlink_if(linkpath, target);
    }
    if (strcmp(ev->subsystem, "block") == 0) {
        unlink_disk_ids(ev->devname);
    }
    if (unlink(path) < 0 && errno != ENOENT) {
        printf("[ERR] devd: unlink %s failed: %s\n", path, strerror(errno));
    }
    printf("[OK] devd: Removed %s\n", path);
}

/* Asks the kernel to replay "add" events for every device below dir (coldplug). */
static int trigger_dir(const char *dir, int depth) {
    if (depth > 32) {
        return 0;
    }
    DIR *d = opendir(dir);
    if (!d) {
        return 0;
    }
    int count = 0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        char child[512];
        int n = snprintf(child, sizeof(child), "%s/%s", dir, ent->d_name);
        if (n <= 0 || (size_t)n >= sizeof(child)) {
            continue;
        }
        if (ent->d_type == DT_DIR) {
            count += trigger_dir(child, depth + 1);
        } else if (ent->d_type == DT_REG && strcmp(ent->d_name, "uevent") == 0) {
            int fd = open(child, O_WRONLY | O_CLOEXEC);
            if (fd >= 0) {
                if (write(fd, "add", 3) == 3) {
                    count++;
                }
                close(fd);
            }
        }
    }
    closedir(d);
    return count;
}

/* Opens the kernel uevent netlink socket with a receive buffer large enough for coldplug. */
static int open_uevent_socket(void) {
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0) {
        printf("[ERR] devd: netlink socket failed: %s\n", strerror(errno));
        return -1;
    }
    int rcvbuf = 4 * 1024 * 1024;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVBUFFORCE, &rcvbuf, sizeof(rcvbuf)) < 0) {
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));
    }

    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = 1; /* kernel uevents */
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        printf("[ERR] devd: netlink bind failed: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    return fd;
}

int main(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    umask(0);

    if (rules_load(RULES_PATH, rules, RULES_MAX, &rule_count) < 0) {
        printf("[ERR] devd: could not read %s: %s\n", RULES_PATH, strerror(errno));
    }

    int sock = open_uevent_socket();
    if (sock < 0) {
        return 1;
    }

    int triggered = trigger_dir("/sys/devices", 0);
    printf("[OK] devd: Listening for uevents (coldplug: %d devices, %zu rules)\n", triggered,
           rule_count);

    char buf[8192];
    while (1) {
        struct sockaddr_nl from;
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &from_len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            if (errno == ENOBUFS) {
                printf("[ERR] devd: uevent buffer overflow, events were lost\n");
                continue;
            }
            printf("[ERR] devd: recv failed: %s\n", strerror(errno));
            return 1;
        }
        buf[n] = '\0';
        if (from_len != sizeof(from) || from.nl_pid != 0) {
            continue; /* only trust messages sent by the kernel */
        }

        struct uevent ev;
        if (uevent_parse(buf, (size_t)n, &ev) < 0) {
            continue;
        }
        if (strcmp(ev.action, "add") == 0) {
            handle_add(&ev);
        } else if (strcmp(ev.action, "remove") == 0) {
            handle_remove(&ev);
        }
    }
}
