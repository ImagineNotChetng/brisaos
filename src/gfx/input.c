#define _GNU_SOURCE

#include "input.h"
#include "input_class.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#define INPUT_DEV_DIR "/dev/input"

static uint64_t event_time_us(const struct input_event *ev) {
    return (uint64_t)ev->input_event_sec * 1000000ull + (uint64_t)ev->input_event_usec;
}

static void queue_push(struct gfx_input *in, const struct gfx_input_event *ev) {
    if (!in || !ev) {
        return;
    }
    if (in->q_count >= GFX_INPUT_QUEUE_CAP) {
        /* Drop oldest event on overflow so latest input stays fresh. */
        in->q_head = (in->q_head + 1u) % GFX_INPUT_QUEUE_CAP;
        in->q_count--;
    }
    size_t tail = (in->q_head + in->q_count) % GFX_INPUT_QUEUE_CAP;
    in->queue[tail] = *ev;
    in->q_count++;
}

int32_t gfx_input_scale_abs(int32_t val, int32_t min_v, int32_t max_v, int32_t range) {
    if (range <= 1) {
        return 0;
    }
    if (max_v <= min_v) {
        if (val < 0) return 0;
        if (val >= range) return range - 1;
        return val;
    }
    if (val <= min_v) {
        return 0;
    }
    if (val >= max_v) {
        return range - 1;
    }
    int64_t num = (int64_t)(val - min_v) * (int64_t)(range - 1);
    int64_t den = (int64_t)(max_v - min_v);
    return (int32_t)((num + den / 2) / den);
}

static int is_pointer_button(uint16_t code) {
    return code == BTN_LEFT || code == BTN_RIGHT || code == BTN_MIDDLE || code == BTN_SIDE ||
           code == BTN_EXTRA || code == BTN_FORWARD || code == BTN_BACK;
}

static void flush_syn(struct gfx_input *in, struct gfx_input_dev *dev, uint64_t ts) {
    if (dev->rel_x != 0 || dev->rel_y != 0) {
        struct gfx_input_event e;
        memset(&e, 0, sizeof(e));
        e.type = GFX_INPUT_POINTER_MOTION;
        e.time_us = ts;
        e.dx = dev->rel_x;
        e.dy = dev->rel_y;
        e.modifiers = in->keymap.modifiers;
        queue_push(in, &e);
        dev->rel_x = 0;
        dev->rel_y = 0;
    }

    if ((dev->kinds & INPUT_TOUCHPAD) != 0 && dev->touch_down && dev->touch_moved) {
        if (dev->touch_have_prev) {
            int32_t raw_dx = dev->touch_cur_x - dev->touch_prev_x;
            int32_t raw_dy = dev->touch_cur_y - dev->touch_prev_y;
            /* Scale high-resolution touchpad units down when axis span exceeds ~1000 units. */
            int32_t span_x = dev->abs_max_x - dev->abs_min_x;
            int32_t span_y = dev->abs_max_y - dev->abs_min_y;
            int32_t div_x = (span_x > 1000) ? (span_x / 400) : 1;
            int32_t div_y = (span_y > 1000) ? (span_y / 300) : 1;
            if (div_x < 1) div_x = 1;
            if (div_y < 1) div_y = 1;
            int32_t dx = raw_dx / div_x;
            int32_t dy = raw_dy / div_y;
            if (dx != 0 || dy != 0) {
                struct gfx_input_event e;
                memset(&e, 0, sizeof(e));
                e.type = GFX_INPUT_POINTER_MOTION;
                e.time_us = ts;
                e.dx = dx;
                e.dy = dy;
                e.modifiers = in->keymap.modifiers;
                queue_push(in, &e);
            }
        }
        dev->touch_prev_x = dev->touch_cur_x;
        dev->touch_prev_y = dev->touch_cur_y;
        dev->touch_have_prev = 1;
        dev->touch_moved = 0;
    } else if (dev->abs_dirty && (dev->kinds & INPUT_TOUCHPAD) == 0) {
        struct gfx_input_event e;
        memset(&e, 0, sizeof(e));
        e.type = GFX_INPUT_POINTER_ABS;
        e.time_us = ts;
        e.modifiers = in->keymap.modifiers;
        e.abs_x_norm = (uint32_t)gfx_input_scale_abs(dev->abs_x, dev->abs_min_x, dev->abs_max_x,
                                                     65536);
        e.abs_y_norm = (uint32_t)gfx_input_scale_abs(dev->abs_y, dev->abs_min_y, dev->abs_max_y,
                                                     65536);
        e.x = gfx_input_scale_abs(dev->abs_x, dev->abs_min_x, dev->abs_max_x, in->screen_w);
        e.y = gfx_input_scale_abs(dev->abs_y, dev->abs_min_y, dev->abs_max_y, in->screen_h);
        queue_push(in, &e);
        dev->abs_dirty = 0;
    }

    if (dev->scroll_x != 0 || dev->scroll_y != 0) {
        struct gfx_input_event e;
        memset(&e, 0, sizeof(e));
        e.type = GFX_INPUT_POINTER_SCROLL;
        e.time_us = ts;
        e.dx = dev->scroll_x;
        e.dy = dev->scroll_y;
        e.modifiers = in->keymap.modifiers;
        queue_push(in, &e);
        dev->scroll_x = 0;
        dev->scroll_y = 0;
    }
}

void gfx_input_feed_raw(struct gfx_input *in, struct gfx_input_dev *dev,
                        const struct input_event *ev) {
    if (!in || !dev || !ev) {
        return;
    }
    uint64_t ts = event_time_us(ev);

    switch (ev->type) {
    case EV_SYN:
        if (ev->code == SYN_REPORT) {
            flush_syn(in, dev, ts);
        }
        break;

    case EV_KEY:
        if (ev->code == BTN_TOUCH) {
            dev->touch_down = (ev->value != 0);
            if (!dev->touch_down) {
                dev->touch_have_prev = 0;
                dev->touch_moved = 0;
            }
            break;
        }
        if (is_pointer_button(ev->code)) {
            if (ev->value == 0 || ev->value == 1) {
                struct gfx_input_event e;
                memset(&e, 0, sizeof(e));
                e.type = GFX_INPUT_POINTER_BUTTON;
                e.time_us = ts;
                e.code = ev->code;
                e.value = ev->value;
                e.modifiers = in->keymap.modifiers;
                queue_push(in, &e);
            }
            break;
        }
        if (ev->code < BTN_MISC) {
            struct gfx_input_event e;
            memset(&e, 0, sizeof(e));
            e.type = GFX_INPUT_KEY;
            e.time_us = ts;
            e.code = ev->code;
            e.value = ev->value;
            gfx_keymap_feed_key(&in->keymap, ev->code, ev->value, &e.codepoint, e.utf8,
                                &e.modifiers);
            queue_push(in, &e);
        }
        break;

    case EV_REL:
        if (ev->code == REL_X) {
            dev->rel_x += ev->value;
        } else if (ev->code == REL_Y) {
            dev->rel_y += ev->value;
        } else if (ev->code == REL_WHEEL) {
            dev->scroll_y += ev->value;
        } else if (ev->code == REL_HWHEEL) {
            dev->scroll_x += ev->value;
        }
        break;

    case EV_ABS:
        if ((dev->kinds & INPUT_TOUCHPAD) != 0) {
            if (ev->code == ABS_X || ev->code == ABS_MT_POSITION_X) {
                dev->touch_cur_x = ev->value;
                dev->touch_moved = 1;
            } else if (ev->code == ABS_Y || ev->code == ABS_MT_POSITION_Y) {
                dev->touch_cur_y = ev->value;
                dev->touch_moved = 1;
            }
        } else {
            if (ev->code == ABS_X) {
                dev->abs_x = ev->value;
                dev->abs_dirty = 1;
            } else if (ev->code == ABS_Y) {
                dev->abs_y = ev->value;
                dev->abs_dirty = 1;
            }
        }
        break;

    default:
        break;
    }
}

static int find_device_by_path(const struct gfx_input *in, const char *path) {
    for (size_t i = 0; i < in->dev_count; i++) {
        if (strcmp(in->devs[i].path, path) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void remove_device_at(struct gfx_input *in, size_t idx) {
    if (idx >= in->dev_count) {
        return;
    }
    if (in->devs[idx].fd >= 0) {
        close(in->devs[idx].fd);
    }
    if (idx + 1 < in->dev_count) {
        memmove(&in->devs[idx], &in->devs[idx + 1],
                (in->dev_count - idx - 1) * sizeof(in->devs[0]));
    }
    in->dev_count--;
}

static int try_open_device(struct gfx_input *in, const char *path) {
    if (in->dev_count >= GFX_INPUT_MAX_DEVS || find_device_by_path(in, path) >= 0) {
        return 0;
    }
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }

    struct input_caps caps;
    memset(&caps, 0, sizeof(caps));
    if (ioctl(fd, EVIOCGBIT(0, sizeof(caps.ev)), caps.ev) < 0) {
        close(fd);
        return -1;
    }
    ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(caps.key)), caps.key);
    ioctl(fd, EVIOCGBIT(EV_REL, sizeof(caps.rel)), caps.rel);
    ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(caps.abs)), caps.abs);
    ioctl(fd, EVIOCGPROP(sizeof(caps.prop)), caps.prop);

    int kinds = input_classify(&caps);
    if ((kinds & (INPUT_KEYBOARD | INPUT_MOUSE | INPUT_TOUCHPAD | INPUT_TOUCHSCREEN)) == 0) {
        close(fd);
        return 0;
    }

    struct gfx_input_dev *dev = &in->devs[in->dev_count];
    memset(dev, 0, sizeof(*dev));
    dev->fd = fd;
    dev->kinds = kinds;
    snprintf(dev->path, sizeof(dev->path), "%s", path);
    if (ioctl(fd, EVIOCGNAME(sizeof(dev->name)), dev->name) < 0) {
        snprintf(dev->name, sizeof(dev->name), "unknown");
    }
    dev->name[sizeof(dev->name) - 1] = '\0';

    if (input_bit(caps.ev, EV_ABS) && input_bit(caps.abs, ABS_X) && input_bit(caps.abs, ABS_Y)) {
        struct input_absinfo ax, ay;
        memset(&ax, 0, sizeof(ax));
        memset(&ay, 0, sizeof(ay));
        if (ioctl(fd, EVIOCGABS(ABS_X), &ax) == 0 && ioctl(fd, EVIOCGABS(ABS_Y), &ay) == 0) {
            dev->has_abs = 1;
            dev->abs_min_x = ax.minimum;
            dev->abs_max_x = ax.maximum;
            dev->abs_min_y = ay.minimum;
            dev->abs_max_y = ay.maximum;
        }
    }

    in->dev_count++;
    return 1;
}

static void scan_input_devices(struct gfx_input *in) {
    DIR *d = opendir(INPUT_DEV_DIR);
    if (!d) {
        return;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "event", 5) != 0) {
            continue;
        }
        char path[300];
        int len = snprintf(path, sizeof(path), "%s/%s", INPUT_DEV_DIR, ent->d_name);
        if (len < 0 || (size_t)len >= sizeof(in->devs[0].path)) {
            continue;
        }
        try_open_device(in, path);
    }
    closedir(d);
}

static int open_input_hotplug_socket(void) {
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    if (fd < 0) {
        return -1;
    }
    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = 1;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void handle_hotplug_events(struct gfx_input *in) {
    if (in->hotplug_fd < 0) {
        return;
    }
    char buf[4096];
    while (1) {
        struct sockaddr_nl from;
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(in->hotplug_fd, buf, sizeof(buf), 0, (struct sockaddr *)&from,
                             &from_len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (from_len != sizeof(from) || from.nl_pid != 0) {
            continue;
        }
        int is_input = 0;
        int is_add = 0;
        int is_remove = 0;
        const char *devname = NULL;
        size_t pos = 0;
        while (pos < (size_t)n) {
            size_t end = pos;
            while (end < (size_t)n && buf[end] != '\0') {
                end++;
            }
            const char *s = buf + pos;
            size_t slen = end - pos;
            if (slen == 15 && memcmp(s, "SUBSYSTEM=input", 15) == 0) {
                is_input = 1;
            } else if (slen == 10 && memcmp(s, "ACTION=add", 10) == 0) {
                is_add = 1;
            } else if (slen == 13 && memcmp(s, "ACTION=remove", 13) == 0) {
                is_remove = 1;
            } else if (slen > 8 && memcmp(s, "DEVNAME=", 8) == 0 && end < (size_t)n) {
                devname = s + 8;
            }
            pos = end + 1;
        }
        if (!is_input || !devname || strncmp(devname, "input/event", 11) != 0) {
            continue;
        }
        char fullpath[64];
        int plen = snprintf(fullpath, sizeof(fullpath), "/dev/%s", devname);
        if (plen < 0 || (size_t)plen >= sizeof(fullpath)) {
            continue;
        }
        if (is_add) {
            try_open_device(in, fullpath);
        } else if (is_remove) {
            int idx = find_device_by_path(in, fullpath);
            if (idx >= 0) {
                remove_device_at(in, (size_t)idx);
            }
        }
    }
}

void gfx_input_init_empty(struct gfx_input *in, int32_t screen_w, int32_t screen_h) {
    if (!in) {
        return;
    }
    memset(in, 0, sizeof(*in));
    in->hotplug_fd = -1;
    in->screen_w = screen_w > 0 ? screen_w : 1;
    in->screen_h = screen_h > 0 ? screen_h : 1;
    gfx_keymap_init(&in->keymap);
}

int gfx_input_init(struct gfx_input *in, const char *keymap_name, int32_t screen_w,
                   int32_t screen_h) {
    if (!in) {
        return -1;
    }
    gfx_input_init_empty(in, screen_w, screen_h);
    if (gfx_keymap_load_name(&in->keymap, keymap_name) < 0) {
        if (keymap_name != NULL) {
            return -1;
        }
        /* Fallback cleanly if /etc/keymap points to an unavailable layout. */
        gfx_keymap_load_name(&in->keymap, "us");
    }
    in->hotplug_fd = open_input_hotplug_socket();
    scan_input_devices(in);
    return 0;
}

void gfx_input_set_screen_size(struct gfx_input *in, int32_t screen_w, int32_t screen_h) {
    if (!in) {
        return;
    }
    in->screen_w = screen_w > 0 ? screen_w : 1;
    in->screen_h = screen_h > 0 ? screen_h : 1;
}

int gfx_input_set_keymap(struct gfx_input *in, const char *keymap_name) {
    if (!in) {
        return -1;
    }
    return gfx_keymap_load_name(&in->keymap, keymap_name);
}

int gfx_input_poll(struct gfx_input *in, int timeout_ms) {
    if (!in) {
        return -1;
    }
    struct pollfd pfds[GFX_INPUT_MAX_DEVS + 1];
    size_t nfds = 0;

    for (size_t i = 0; i < in->dev_count; i++) {
        pfds[nfds].fd = in->devs[i].fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }
    int hotplug_slot = -1;
    if (in->hotplug_fd >= 0) {
        hotplug_slot = (int)nfds;
        pfds[nfds].fd = in->hotplug_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        nfds++;
    }

    if (nfds == 0) {
        return (int)in->q_count;
    }

    int ready = poll(pfds, (nfds_t)nfds, timeout_ms);
    if (ready < 0) {
        if (errno == EINTR) {
            return (int)in->q_count;
        }
        return -1;
    }
    if (ready == 0) {
        return (int)in->q_count;
    }

    /* Read backwards so device removal on ENODEV never shifts unread indices. */
    for (size_t i = in->dev_count; i > 0; i--) {
        size_t idx = i - 1;
        short rev = pfds[idx].revents;
        if (rev == 0) {
            continue;
        }
        if ((rev & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            remove_device_at(in, idx);
            continue;
        }
        if ((rev & POLLIN) != 0) {
            struct input_event batch[32];
            while (1) {
                ssize_t n = read(in->devs[idx].fd, batch, sizeof(batch));
                if (n < 0) {
                    if (errno == EINTR) {
                        continue;
                    }
                    if (errno == ENODEV) {
                        remove_device_at(in, idx);
                    }
                    break;
                }
                if (n == 0) {
                    break;
                }
                size_t count = (size_t)n / sizeof(struct input_event);
                for (size_t k = 0; k < count; k++) {
                    gfx_input_feed_raw(in, &in->devs[idx], &batch[k]);
                }
            }
        }
    }

    if (hotplug_slot >= 0 && (pfds[hotplug_slot].revents & POLLIN) != 0) {
        handle_hotplug_events(in);
    }

    return (int)in->q_count;
}

int gfx_input_next(struct gfx_input *in, struct gfx_input_event *out) {
    if (!in || !out || in->q_count == 0) {
        return 0;
    }
    *out = in->queue[in->q_head];
    in->q_head = (in->q_head + 1u) % GFX_INPUT_QUEUE_CAP;
    in->q_count--;
    return 1;
}

void gfx_input_close(struct gfx_input *in) {
    if (!in) {
        return;
    }
    for (size_t i = 0; i < in->dev_count; i++) {
        if (in->devs[i].fd >= 0) {
            close(in->devs[i].fd);
            in->devs[i].fd = -1;
        }
    }
    in->dev_count = 0;
    if (in->hotplug_fd >= 0) {
        close(in->hotplug_fd);
        in->hotplug_fd = -1;
    }
    in->q_head = 0;
    in->q_count = 0;
}

void gfx_input_reopen(struct gfx_input *in) {
    if (!in) {
        return;
    }
    gfx_input_close(in);
    in->keymap.lshift = 0;
    in->keymap.rshift = 0;
    in->keymap.lctrl = 0;
    in->keymap.rctrl = 0;
    in->keymap.lalt = 0;
    in->keymap.ralt = 0;
    in->keymap.lsuper = 0;
    in->keymap.rsuper = 0;
    in->keymap.modifiers &= (GFX_MOD_CAPS | GFX_MOD_NUM);
    in->keymap.pending_dead = GFX_DEAD_NONE;
    in->hotplug_fd = open_input_hotplug_socket();
    scan_input_devices(in);
}
