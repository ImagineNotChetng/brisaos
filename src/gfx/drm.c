#define _GNU_SOURCE

#include "drm.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DRM_MAX_RES_ITEMS 256u

/* Retries a DRM ioctl if interrupted by a signal. */
static int drm_ioctl(int fd, unsigned long req, void *arg) {
    int ret;
    do {
        ret = ioctl(fd, req, arg);
    } while (ret < 0 && errno == EINTR);
    return ret;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

int drm_parse_color(const char *str, uint32_t *out_xrgb) {
    if (!str || !out_xrgb) {
        return -1;
    }
    if (str[0] == '#') {
        str++;
    } else if (str[0] == '0' && (str[1] == 'x' || str[1] == 'X')) {
        str += 2;
    }
    if (strlen(str) != 6) {
        return -1;
    }
    uint32_t val = 0;
    for (int i = 0; i < 6; i++) {
        int d = hex_val(str[i]);
        if (d < 0) {
            return -1;
        }
        val = (val << 4) | (uint32_t)d;
    }
    *out_xrgb = val;
    return 0;
}

const char *drm_connector_type_name(uint32_t connector_type) {
    switch (connector_type) {
    case DRM_MODE_CONNECTOR_VGA:
        return "VGA";
    case DRM_MODE_CONNECTOR_DVII:
        return "DVI-I";
    case DRM_MODE_CONNECTOR_DVID:
        return "DVI-D";
    case DRM_MODE_CONNECTOR_DVIA:
        return "DVI-A";
    case DRM_MODE_CONNECTOR_Composite:
        return "Composite";
    case DRM_MODE_CONNECTOR_SVIDEO:
        return "SVIDEO";
    case DRM_MODE_CONNECTOR_LVDS:
        return "LVDS";
    case DRM_MODE_CONNECTOR_Component:
        return "Component";
    case DRM_MODE_CONNECTOR_9PinDIN:
        return "DIN";
    case DRM_MODE_CONNECTOR_DisplayPort:
        return "DP";
    case DRM_MODE_CONNECTOR_HDMIA:
        return "HDMI-A";
    case DRM_MODE_CONNECTOR_HDMIB:
        return "HDMI-B";
    case DRM_MODE_CONNECTOR_TV:
        return "TV";
    case DRM_MODE_CONNECTOR_eDP:
        return "eDP";
    case DRM_MODE_CONNECTOR_VIRTUAL:
        return "Virtual";
    case DRM_MODE_CONNECTOR_DSI:
        return "DSI";
    case DRM_MODE_CONNECTOR_DPI:
        return "DPI";
    case DRM_MODE_CONNECTOR_WRITEBACK:
        return "Writeback";
    default:
        return "Unknown";
    }
}

uint32_t drm_mode_refresh_hz(const struct drm_mode_modeinfo *mode) {
    if (!mode) {
        return 0;
    }
    if (mode->vrefresh != 0) {
        return mode->vrefresh;
    }
    if (mode->htotal == 0 || mode->vtotal == 0) {
        return 0;
    }
    uint64_t denom = (uint64_t)mode->htotal * (uint64_t)mode->vtotal;
    if (mode->vscan > 1) {
        denom *= (uint64_t)mode->vscan;
    }
    return (uint32_t)(((uint64_t)mode->clock * 1000ull + denom / 2ull) / denom);
}

static int parse_u32_part(const char **p, uint32_t max_val, uint32_t *out) {
    const char *s = *p;
    if (*s < '0' || *s > '9') {
        return -1;
    }
    uint64_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint64_t)(*s - '0');
        if (v > max_val) {
            return -1;
        }
        s++;
    }
    if (v == 0) {
        return -1;
    }
    *p = s;
    *out = (uint32_t)v;
    return 0;
}

int drm_parse_mode_spec(const char *spec, uint32_t *out_w, uint32_t *out_h, uint32_t *out_hz) {
    if (!spec || !out_w || !out_h || !out_hz) {
        return -1;
    }
    const char *p = spec;
    uint32_t w = 0, h = 0, hz = 0;
    if (parse_u32_part(&p, 16384u, &w) < 0) {
        return -1;
    }
    if (*p != 'x' && *p != 'X') {
        return -1;
    }
    p++;
    if (parse_u32_part(&p, 16384u, &h) < 0) {
        return -1;
    }
    if (*p == '@') {
        p++;
        if (parse_u32_part(&p, 1000u, &hz) < 0) {
            return -1;
        }
    }
    if (*p != '\0') {
        return -1;
    }
    *out_w = w;
    *out_h = h;
    *out_hz = hz;
    return 0;
}

int drm_select_preferred_mode(const struct drm_mode_modeinfo *modes, uint32_t count) {
    if (!modes || count == 0) {
        return -1;
    }
    int best = 0;
    uint64_t best_area = 0;
    uint32_t best_vrefresh = 0;
    int found_pref = 0;

    for (uint32_t i = 0; i < count; i++) {
        int pref = (modes[i].type & DRM_MODE_TYPE_PREFERRED) != 0;
        uint64_t area = (uint64_t)modes[i].hdisplay * (uint64_t)modes[i].vdisplay;
        uint32_t hz = drm_mode_refresh_hz(&modes[i]);
        if (pref && !found_pref) {
            found_pref = 1;
            best = (int)i;
            best_area = area;
            best_vrefresh = hz;
        } else if (pref == found_pref) {
            if (area > best_area || (area == best_area && hz > best_vrefresh)) {
                best = (int)i;
                best_area = area;
                best_vrefresh = hz;
            }
        }
    }
    return best;
}

int drm_find_mode(const struct drm_mode_modeinfo *modes, uint32_t count, uint32_t w, uint32_t h,
                  uint32_t hz) {
    if (!modes || count == 0 || w == 0 || h == 0) {
        return -1;
    }
    int best = -1;
    int best_pref = 0;
    uint32_t best_hz = 0;

    for (uint32_t i = 0; i < count; i++) {
        if (modes[i].hdisplay != w || modes[i].vdisplay != h) {
            continue;
        }
        uint32_t mhz = drm_mode_refresh_hz(&modes[i]);
        if (hz > 0) {
            if (mhz == hz) {
                return (int)i;
            }
            continue;
        }
        int pref = (modes[i].type & DRM_MODE_TYPE_PREFERRED) != 0;
        if (best < 0 || (pref && !best_pref) || (pref == best_pref && mhz > best_hz)) {
            best = (int)i;
            best_pref = pref;
            best_hz = mhz;
        }
    }
    return best;
}

int drm_modes_equal(const struct drm_mode_modeinfo *a, const struct drm_mode_modeinfo *b) {
    if (!a || !b) {
        return 0;
    }
    return a->hdisplay == b->hdisplay && a->vdisplay == b->vdisplay && a->clock == b->clock &&
           a->htotal == b->htotal && a->vtotal == b->vtotal && a->flags == b->flags &&
           drm_mode_refresh_hz(a) == drm_mode_refresh_hz(b);
}

uint32_t drm_select_crtc_from_mask(const uint32_t *crtc_ids, uint32_t crtc_count,
                                   uint32_t possible_crtcs) {
    if (!crtc_ids) {
        return 0;
    }
    uint32_t limit = crtc_count < 32u ? crtc_count : 32u;
    for (uint32_t i = 0; i < limit; i++) {
        if ((possible_crtcs & (1u << i)) != 0 && crtc_ids[i] != 0) {
            return crtc_ids[i];
        }
    }
    return 0;
}

int drm_is_hotplug_uevent(const char *buf, size_t len) {
    if (!buf || len == 0) {
        return 0;
    }
    int is_drm = 0;
    int is_hotplug = 0;
    size_t pos = 0;
    while (pos < len) {
        size_t end = pos;
        while (end < len && buf[end] != '\0') {
            end++;
        }
        size_t slen = end - pos;
        if (slen == 13 && memcmp(buf + pos, "SUBSYSTEM=drm", 13) == 0) {
            is_drm = 1;
        } else if (slen == 9 && memcmp(buf + pos, "HOTPLUG=1", 9) == 0) {
            is_hotplug = 1;
        }
        pos = end + 1;
    }
    return is_drm && is_hotplug;
}

void drm_fb_fill_solid(struct drm_fb *fb, uint32_t xrgb) {
    if (!fb || !fb->map) {
        return;
    }
    uint32_t pixel = xrgb & 0x00ffffffu;
    for (uint32_t y = 0; y < fb->height; y++) {
        uint8_t *row = fb->map + (size_t)y * (size_t)fb->pitch;
        uint32_t *px = (uint32_t *)(void *)row;
        for (uint32_t x = 0; x < fb->width; x++) {
            px[x] = pixel;
        }
    }
}

void drm_fb_fill_rect(struct drm_fb *fb, uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                      uint32_t xrgb) {
    if (!fb || !fb->map || x >= fb->width || y >= fb->height || w == 0 || h == 0) {
        return;
    }
    uint32_t x_end = (w > fb->width - x) ? fb->width : x + w;
    uint32_t y_end = (h > fb->height - y) ? fb->height : y + h;
    uint32_t pixel = xrgb & 0x00ffffffu;
    for (uint32_t row_y = y; row_y < y_end; row_y++) {
        uint8_t *row = fb->map + (size_t)row_y * (size_t)fb->pitch;
        uint32_t *px = (uint32_t *)(void *)row;
        for (uint32_t col_x = x; col_x < x_end; col_x++) {
            px[col_x] = pixel;
        }
    }
}

int drm_parse_flip_events(const uint8_t *buf, size_t len, uint64_t want_user_data,
                          struct drm_flip_event *out) {
    if (!buf && len > 0) {
        return -1;
    }
    size_t off = 0;
    while (off + sizeof(struct drm_event) <= len) {
        struct drm_event hdr;
        memcpy(&hdr, buf + off, sizeof(hdr));
        if (hdr.length < sizeof(struct drm_event) || hdr.length > len - off) {
            return -1;
        }
        if (hdr.type == DRM_EVENT_FLIP_COMPLETE && hdr.length >= sizeof(struct drm_event_vblank)) {
            struct drm_event_vblank vbl;
            memcpy(&vbl, buf + off, sizeof(vbl));
            if (want_user_data == 0 || vbl.user_data == want_user_data) {
                if (out) {
                    out->user_data = vbl.user_data;
                    out->sequence = vbl.sequence;
                    out->tv_sec = vbl.tv_sec;
                    out->tv_usec = vbl.tv_usec;
                    out->crtc_id = vbl.crtc_id;
                }
                return 1;
            }
        }
        off += hdr.length;
    }
    return 0;
}

/* Finds a usable CRTC for a connector, preferring its currently attached encoder/CRTC, while
 * avoiding any CRTC bit already marked in *used_crtc_mask.
 */
static uint32_t pick_crtc_for_connector_masked(int fd, const struct drm_mode_get_connector *conn,
                                               const uint32_t *enc_ids, uint32_t enc_count,
                                               const uint32_t *crtc_ids, uint32_t crtc_count,
                                               uint32_t *used_crtc_mask) {
    uint32_t limit = crtc_count < 32u ? crtc_count : 32u;
    if (conn->encoder_id != 0) {
        struct drm_mode_get_encoder enc;
        memset(&enc, 0, sizeof(enc));
        enc.encoder_id = conn->encoder_id;
        if (drm_ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0 && enc.crtc_id != 0) {
            for (uint32_t i = 0; i < limit; i++) {
                if (crtc_ids[i] == enc.crtc_id &&
                    (!used_crtc_mask || (*used_crtc_mask & (1u << i)) == 0)) {
                    if (used_crtc_mask) {
                        *used_crtc_mask |= (1u << i);
                    }
                    return enc.crtc_id;
                }
            }
        }
    }
    if (!enc_ids) {
        return 0;
    }
    for (uint32_t i = 0; i < enc_count; i++) {
        struct drm_mode_get_encoder enc;
        memset(&enc, 0, sizeof(enc));
        enc.encoder_id = enc_ids[i];
        if (drm_ioctl(fd, DRM_IOCTL_MODE_GETENCODER, &enc) == 0) {
            uint32_t avail = enc.possible_crtcs & ~(used_crtc_mask ? *used_crtc_mask : 0u);
            uint32_t crtc = drm_select_crtc_from_mask(crtc_ids, crtc_count, avail);
            if (crtc != 0) {
                if (used_crtc_mask) {
                    for (uint32_t b = 0; b < limit; b++) {
                        if (crtc_ids[b] == crtc) {
                            *used_crtc_mask |= (1u << b);
                            break;
                        }
                    }
                }
                return crtc;
            }
        }
    }
    return 0;
}

/* Queries a connector's status, modes, and encoders and selects it if connected. */
static int probe_connector(int fd, uint32_t conn_id, const uint32_t *crtc_ids, uint32_t crtc_count,
                           uint32_t *used_crtc_mask, struct drm_device *dev) {
    struct drm_mode_get_connector conn;
    memset(&conn, 0, sizeof(conn));
    conn.connector_id = conn_id;
    if (drm_ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) {
        return -1;
    }
    if (conn.connection != DRM_CONN_CONNECTED || conn.count_modes == 0 ||
        conn.count_modes > DRM_MAX_RES_ITEMS || conn.count_encoders > DRM_MAX_RES_ITEMS) {
        return -1;
    }

    struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof(*modes));
    uint32_t *enc_ids =
        conn.count_encoders > 0 ? calloc(conn.count_encoders, sizeof(*enc_ids)) : NULL;
    if (!modes || (conn.count_encoders > 0 && !enc_ids)) {
        free(modes);
        free(enc_ids);
        return -1;
    }

    uint32_t want_modes = conn.count_modes;
    uint32_t want_encs = conn.count_encoders;
    memset(&conn, 0, sizeof(conn));
    conn.connector_id = conn_id;
    conn.modes_ptr = (uint64_t)(uintptr_t)modes;
    conn.count_modes = want_modes;
    conn.encoders_ptr = (uint64_t)(uintptr_t)enc_ids;
    conn.count_encoders = want_encs;

    int rc = -1;
    if (drm_ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) == 0 &&
        conn.connection == DRM_CONN_CONNECTED && conn.count_modes > 0) {
        uint32_t got_modes = conn.count_modes < want_modes ? conn.count_modes : want_modes;
        uint32_t got_encs = conn.count_encoders < want_encs ? conn.count_encoders : want_encs;
        int mode_idx = drm_select_preferred_mode(modes, got_modes);
        uint32_t crtc_id = pick_crtc_for_connector_masked(fd, &conn, enc_ids, got_encs, crtc_ids,
                                                          crtc_count, used_crtc_mask);
        if (mode_idx >= 0 && crtc_id != 0) {
            dev->connector_id = conn.connector_id;
            dev->connector_type = conn.connector_type;
            dev->connector_type_id = conn.connector_type_id;
            dev->mm_width = conn.mm_width;
            dev->mm_height = conn.mm_height;
            dev->crtc_id = crtc_id;
            dev->modes = modes;
            dev->mode_count = got_modes;
            dev->preferred_mode_idx = mode_idx;
            dev->mode = modes[mode_idx];
            modes = NULL; /* ownership transferred to dev */
            rc = 0;
        }
    }

    free(modes);
    free(enc_ids);
    return rc;
}

int drm_open_all(const char *path, struct drm_device *devs, size_t max_devs, size_t *out_count) {
    if (!devs || max_devs == 0 || !out_count) {
        errno = EINVAL;
        return -1;
    }
    *out_count = 0;
    for (size_t i = 0; i < max_devs; i++) {
        memset(&devs[i], 0, sizeof(devs[i]));
        devs[i].fd = -1;
        devs[i].preferred_mode_idx = -1;
    }

    const char *dev_path = path ? path : DRM_DEFAULT_DEVICE;
    int fd = open(dev_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }

    struct drm_get_cap cap;
    memset(&cap, 0, sizeof(cap));
    cap.capability = DRM_CAP_DUMB_BUFFER;
    if (drm_ioctl(fd, DRM_IOCTL_GET_CAP, &cap) < 0 || cap.value == 0) {
        close(fd);
        errno = ENOTSUP;
        return -1;
    }

    struct drm_mode_card_res res;
    memset(&res, 0, sizeof(res));
    if (drm_ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        close(fd);
        return -1;
    }
    if (res.count_connectors == 0 || res.count_crtcs == 0 ||
        res.count_connectors > DRM_MAX_RES_ITEMS || res.count_crtcs > DRM_MAX_RES_ITEMS) {
        close(fd);
        errno = ENODEV;
        return -1;
    }

    uint32_t *crtc_ids = calloc(res.count_crtcs, sizeof(*crtc_ids));
    uint32_t *conn_ids = calloc(res.count_connectors, sizeof(*conn_ids));
    if (!crtc_ids || !conn_ids) {
        free(crtc_ids);
        free(conn_ids);
        close(fd);
        return -1;
    }

    uint32_t want_crtcs = res.count_crtcs;
    uint32_t want_conns = res.count_connectors;
    memset(&res, 0, sizeof(res));
    res.crtc_id_ptr = (uint64_t)(uintptr_t)crtc_ids;
    res.count_crtcs = want_crtcs;
    res.connector_id_ptr = (uint64_t)(uintptr_t)conn_ids;
    res.count_connectors = want_conns;

    if (drm_ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) < 0) {
        free(crtc_ids);
        free(conn_ids);
        close(fd);
        return -1;
    }

    uint32_t got_crtcs = res.count_crtcs < want_crtcs ? res.count_crtcs : want_crtcs;
    uint32_t got_conns = res.count_connectors < want_conns ? res.count_connectors : want_conns;
    uint32_t used_crtc_mask = 0;
    size_t found = 0;

    for (uint32_t i = 0; i < got_conns && found < max_devs; i++) {
        if (probe_connector(fd, conn_ids[i], crtc_ids, got_crtcs, &used_crtc_mask, &devs[found]) ==
            0) {
            devs[found].fd = fd;
            devs[found].shared_fd = (found > 0) ? 1 : 0;
            devs[found].saved_crtc.crtc_id = devs[found].crtc_id;
            if (drm_ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &devs[found].saved_crtc) == 0) {
                devs[found].saved_crtc_valid = 1;
            }
            found++;
        }
    }

    free(crtc_ids);
    free(conn_ids);

    if (found == 0) {
        close(fd);
        errno = ENODEV;
        return -1;
    }
    *out_count = found;
    return 0;
}

int drm_open(const char *path, struct drm_device *dev) {
    size_t count = 0;
    return drm_open_all(path, dev, 1u, &count);
}

void drm_close_all(struct drm_device *devs, size_t count) {
    if (!devs || count == 0) {
        return;
    }
    /* Close borrowed outputs first, then the fd-owning devs[0] last. */
    for (size_t i = count; i > 0; i--) {
        drm_close(&devs[i - 1]);
    }
}

int drm_refresh_modes(struct drm_device *dev) {
    if (!dev || dev->fd < 0 || dev->connector_id == 0) {
        errno = EINVAL;
        return -1;
    }
    /* count_modes == 0 asks the kernel to force-probe the connector for fresh modes/EDID. */
    struct drm_mode_get_connector conn;
    memset(&conn, 0, sizeof(conn));
    conn.connector_id = dev->connector_id;
    if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0) {
        return -1;
    }
    if (conn.connection != DRM_CONN_CONNECTED || conn.count_modes == 0 ||
        conn.count_modes > DRM_MAX_RES_ITEMS) {
        errno = ENODEV;
        return -1;
    }

    struct drm_mode_modeinfo *modes = calloc(conn.count_modes, sizeof(*modes));
    if (!modes) {
        return -1;
    }
    uint32_t want_modes = conn.count_modes;
    memset(&conn, 0, sizeof(conn));
    conn.connector_id = dev->connector_id;
    conn.modes_ptr = (uint64_t)(uintptr_t)modes;
    conn.count_modes = want_modes;
    if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_GETCONNECTOR, &conn) < 0 ||
        conn.connection != DRM_CONN_CONNECTED || conn.count_modes == 0) {
        free(modes);
        errno = ENODEV;
        return -1;
    }

    uint32_t got_modes = conn.count_modes < want_modes ? conn.count_modes : want_modes;
    int pref = drm_select_preferred_mode(modes, got_modes);
    free(dev->modes);
    dev->modes = modes;
    dev->mode_count = got_modes;
    dev->preferred_mode_idx = pref;
    dev->mm_width = conn.mm_width;
    dev->mm_height = conn.mm_height;
    return 0;
}

int drm_set_mode(struct drm_device *dev, const struct drm_mode_modeinfo *mode) {
    if (!dev || !mode || mode->hdisplay == 0 || mode->vdisplay == 0) {
        errno = EINVAL;
        return -1;
    }
    dev->mode = *mode;
    return 0;
}

int drm_open_hotplug_socket(void) {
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

int drm_poll_hotplug(int nl_fd) {
    if (nl_fd < 0) {
        return 0;
    }
    int saw_hotplug = 0;
    char buf[4096];
    while (1) {
        struct sockaddr_nl from;
        socklen_t from_len = sizeof(from);
        ssize_t n = recvfrom(nl_fd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (from_len == sizeof(from) && from.nl_pid == 0 &&
            drm_is_hotplug_uevent(buf, (size_t)n)) {
            saw_hotplug = 1;
        }
    }
    return saw_hotplug;
}

int drm_fb_create(int fd, uint32_t width, uint32_t height, struct drm_fb *fb) {
    if (fd < 0 || width == 0 || height == 0 || !fb) {
        errno = EINVAL;
        return -1;
    }
    memset(fb, 0, sizeof(*fb));

    struct drm_mode_create_dumb creq;
    memset(&creq, 0, sizeof(creq));
    creq.width = width;
    creq.height = height;
    creq.bpp = 32;
    if (drm_ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
        return -1;
    }

    struct drm_mode_fb_cmd fb_cmd;
    memset(&fb_cmd, 0, sizeof(fb_cmd));
    fb_cmd.width = width;
    fb_cmd.height = height;
    fb_cmd.pitch = creq.pitch;
    fb_cmd.bpp = 32;
    fb_cmd.depth = 24;
    fb_cmd.handle = creq.handle;
    if (drm_ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fb_cmd) < 0) {
        struct drm_mode_destroy_dumb dreq = {.handle = creq.handle};
        drm_ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        return -1;
    }

    struct drm_mode_map_dumb mreq;
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = creq.handle;
    if (drm_ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
        unsigned int rm_id = fb_cmd.fb_id;
        drm_ioctl(fd, DRM_IOCTL_MODE_RMFB, &rm_id);
        struct drm_mode_destroy_dumb dreq = {.handle = creq.handle};
        drm_ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        return -1;
    }

    void *map = mmap(NULL, (size_t)creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                     (off_t)mreq.offset);
    if (map == MAP_FAILED) {
        unsigned int rm_id = fb_cmd.fb_id;
        drm_ioctl(fd, DRM_IOCTL_MODE_RMFB, &rm_id);
        struct drm_mode_destroy_dumb dreq = {.handle = creq.handle};
        drm_ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        return -1;
    }

    fb->width = width;
    fb->height = height;
    fb->pitch = creq.pitch;
    fb->size = creq.size;
    fb->handle = creq.handle;
    fb->fb_id = fb_cmd.fb_id;
    fb->map = (uint8_t *)map;
    return 0;
}

void drm_fb_destroy(int fd, struct drm_fb *fb) {
    if (!fb) {
        return;
    }
    if (fb->map && fb->size > 0) {
        munmap(fb->map, (size_t)fb->size);
    }
    if (fd >= 0 && fb->fb_id != 0) {
        unsigned int rm_id = fb->fb_id;
        drm_ioctl(fd, DRM_IOCTL_MODE_RMFB, &rm_id);
    }
    if (fd >= 0 && fb->handle != 0) {
        struct drm_mode_destroy_dumb dreq;
        memset(&dreq, 0, sizeof(dreq));
        dreq.handle = fb->handle;
        drm_ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    }
    memset(fb, 0, sizeof(*fb));
}

int drm_set_crtc(struct drm_device *dev, const struct drm_fb *fb) {
    if (!dev || dev->fd < 0 || !fb) {
        errno = EINVAL;
        return -1;
    }
    struct drm_mode_crtc crtc;
    memset(&crtc, 0, sizeof(crtc));
    crtc.set_connectors_ptr = (uint64_t)(uintptr_t)&dev->connector_id;
    crtc.count_connectors = 1;
    crtc.crtc_id = dev->crtc_id;
    crtc.fb_id = fb->fb_id;
    crtc.mode = dev->mode;
    crtc.mode_valid = 1;
    return drm_ioctl(dev->fd, DRM_IOCTL_MODE_SETCRTC, &crtc);
}

static uint64_t monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000L);
}

int drm_swapchain_init(struct drm_device *dev, struct drm_swapchain *sc) {
    if (!dev || dev->fd < 0 || !sc) {
        errno = EINVAL;
        return -1;
    }
    memset(sc, 0, sizeof(*sc));
    if (drm_fb_create(dev->fd, dev->mode.hdisplay, dev->mode.vdisplay, &sc->bufs[0]) < 0) {
        return -1;
    }
    if (drm_fb_create(dev->fd, dev->mode.hdisplay, dev->mode.vdisplay, &sc->bufs[1]) < 0) {
        drm_fb_destroy(dev->fd, &sc->bufs[0]);
        return -1;
    }
    drm_fb_fill_solid(&sc->bufs[0], 0x00000000u);
    drm_fb_fill_solid(&sc->bufs[1], 0x00000000u);
    if (drm_set_crtc(dev, &sc->bufs[0]) < 0) {
        drm_fb_destroy(dev->fd, &sc->bufs[1]);
        drm_fb_destroy(dev->fd, &sc->bufs[0]);
        return -1;
    }
    sc->front = 0;
    return 0;
}

int drm_swapchain_resize(struct drm_device *dev, struct drm_swapchain *sc,
                         const struct drm_mode_modeinfo *new_mode, uint32_t fill_color) {
    if (!dev || dev->fd < 0 || !sc || !new_mode || new_mode->hdisplay == 0 ||
        new_mode->vdisplay == 0) {
        errno = EINVAL;
        return -1;
    }
    struct drm_fb next_bufs[2];
    if (drm_fb_create(dev->fd, new_mode->hdisplay, new_mode->vdisplay, &next_bufs[0]) < 0) {
        return -1;
    }
    if (drm_fb_create(dev->fd, new_mode->hdisplay, new_mode->vdisplay, &next_bufs[1]) < 0) {
        drm_fb_destroy(dev->fd, &next_bufs[0]);
        return -1;
    }
    drm_fb_fill_solid(&next_bufs[0], fill_color);
    drm_fb_fill_solid(&next_bufs[1], fill_color);

    struct drm_mode_modeinfo prev_mode = dev->mode;
    dev->mode = *new_mode;
    if (drm_set_crtc(dev, &next_bufs[0]) < 0) {
        dev->mode = prev_mode;
        drm_fb_destroy(dev->fd, &next_bufs[1]);
        drm_fb_destroy(dev->fd, &next_bufs[0]);
        return -1;
    }

    /* Old buffers are no longer scanned out; destroy them cleanly now. */
    drm_fb_destroy(dev->fd, &sc->bufs[0]);
    drm_fb_destroy(dev->fd, &sc->bufs[1]);
    sc->bufs[0] = next_bufs[0];
    sc->bufs[1] = next_bufs[1];
    sc->front = 0;
    return 0;
}

struct drm_fb *drm_swapchain_back(struct drm_swapchain *sc) {
    if (!sc) {
        return NULL;
    }
    return &sc->bufs[sc->front ^ 1];
}

int drm_swapchain_flip_async(struct drm_device *dev, struct drm_swapchain *sc,
                             uint64_t *out_cookie) {
    if (!dev || dev->fd < 0 || !sc) {
        errno = EINVAL;
        return -1;
    }
    int next = sc->front ^ 1;
    uint64_t cookie = ((uint64_t)dev->crtc_id << 32) | ((sc->flip_count + 1u) & 0xffffffffu);

    struct drm_mode_crtc_page_flip pf;
    memset(&pf, 0, sizeof(pf));
    pf.crtc_id = dev->crtc_id;
    pf.fb_id = sc->bufs[next].fb_id;
    pf.flags = DRM_MODE_PAGE_FLIP_EVENT;
    pf.user_data = cookie;

    if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_PAGE_FLIP, &pf) < 0) {
        return -1;
    }
    if (out_cookie) {
        *out_cookie = cookie;
    }
    return 0;
}

int drm_read_flip_events(int fd, struct drm_flip_event *out_events, size_t max_events) {
    if (fd < 0 || (!out_events && max_events > 0)) {
        errno = EINVAL;
        return -1;
    }
    size_t count = 0;
    while (count < max_events) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
        int pr = poll(&pfd, 1, 0);
        if (pr <= 0 || (pfd.revents & POLLIN) == 0) {
            break;
        }
        uint8_t evbuf[1024];
        ssize_t n = read(fd, evbuf, sizeof(evbuf));
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                break;
            }
            return -1;
        }
        if (n == 0) {
            break;
        }
        size_t off = 0;
        while (off + sizeof(struct drm_event) <= (size_t)n) {
            struct drm_event hdr;
            memcpy(&hdr, evbuf + off, sizeof(hdr));
            if (hdr.length < sizeof(struct drm_event) || hdr.length > (size_t)n - off) {
                break;
            }
            if (hdr.type == DRM_EVENT_FLIP_COMPLETE &&
                hdr.length >= sizeof(struct drm_event_vblank) && count < max_events) {
                struct drm_event_vblank vbl;
                memcpy(&vbl, evbuf + off, sizeof(vbl));
                out_events[count].user_data = vbl.user_data;
                out_events[count].sequence = vbl.sequence;
                out_events[count].tv_sec = vbl.tv_sec;
                out_events[count].tv_usec = vbl.tv_usec;
                out_events[count].crtc_id = vbl.crtc_id;
                count++;
            }
            off += hdr.length;
        }
    }
    return (int)count;
}

void drm_swapchain_complete_flip(struct drm_swapchain *sc, const struct drm_flip_event *ev) {
    if (!sc) {
        return;
    }
    sc->front ^= 1;
    sc->flip_count++;
    if (ev) {
        sc->last_sequence = ev->sequence;
        sc->last_time_us = (uint64_t)ev->tv_sec * 1000000ull + (uint64_t)ev->tv_usec;
    }
}

int drm_swapchain_handle_flip_event(struct drm_device *dev, struct drm_swapchain *sc,
                                    uint64_t expected_cookie) {
    if (!dev || dev->fd < 0 || !sc) {
        errno = EINVAL;
        return -1;
    }
    uint8_t evbuf[1024];
    ssize_t n = read(dev->fd, evbuf, sizeof(evbuf));
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN) {
            return 0;
        }
        return -1;
    }
    if (n == 0) {
        return 0;
    }
    struct drm_flip_event fev;
    int parsed = drm_parse_flip_events(evbuf, (size_t)n, expected_cookie, &fev);
    if (parsed < 0) {
        errno = EPROTO;
        return -1;
    }
    if (parsed > 0) {
        drm_swapchain_complete_flip(sc, &fev);
        return 1;
    }
    return 0;
}

int drm_swapchain_flip(struct drm_device *dev, struct drm_swapchain *sc, int timeout_ms) {
    uint64_t cookie = 0;
    if (drm_swapchain_flip_async(dev, sc, &cookie) < 0) {
        return -1;
    }

    uint64_t deadline = monotonic_ms() + (uint64_t)(timeout_ms > 0 ? timeout_ms : 2000);
    while (1) {
        uint64_t now = monotonic_ms();
        if (now >= deadline) {
            errno = ETIMEDOUT;
            return -1;
        }
        int rem = (int)(deadline - now);
        struct pollfd pfd = {.fd = dev->fd, .events = POLLIN, .revents = 0};
        int pr = poll(&pfd, 1, rem);
        if (pr < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (pr == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        int done = drm_swapchain_handle_flip_event(dev, sc, cookie);
        if (done < 0) {
            return -1;
        }
        if (done > 0) {
            return 0;
        }
    }
}

void drm_swapchain_destroy(struct drm_device *dev, struct drm_swapchain *sc) {
    if (!dev || !sc) {
        return;
    }
    drm_fb_destroy(dev->fd, &sc->bufs[0]);
    drm_fb_destroy(dev->fd, &sc->bufs[1]);
    memset(sc, 0, sizeof(*sc));
}

void drm_restore_crtc(struct drm_device *dev) {
    if (!dev || dev->fd < 0 || !dev->saved_crtc_valid) {
        return;
    }
    if (dev->saved_crtc.fb_id != 0) {
        struct drm_mode_crtc restore = dev->saved_crtc;
        restore.set_connectors_ptr = (uint64_t)(uintptr_t)&dev->connector_id;
        restore.count_connectors = 1;
        drm_ioctl(dev->fd, DRM_IOCTL_MODE_SETCRTC, &restore);
    }
    dev->saved_crtc_valid = 0;
}

int drm_suspend_crtc(struct drm_device *dev) {
    if (!dev || dev->fd < 0) {
        errno = EINVAL;
        return -1;
    }
    if (!dev->saved_crtc_valid || dev->saved_crtc.fb_id == 0) {
        return 0;
    }
    struct drm_mode_crtc restore = dev->saved_crtc;
    restore.set_connectors_ptr = (uint64_t)(uintptr_t)&dev->connector_id;
    restore.count_connectors = 1;
    return drm_ioctl(dev->fd, DRM_IOCTL_MODE_SETCRTC, &restore);
}

int drm_resume_crtc(struct drm_device *dev, const struct drm_swapchain *sc) {
    if (!dev || dev->fd < 0 || !sc) {
        errno = EINVAL;
        return -1;
    }
    return drm_set_crtc(dev, &sc->bufs[sc->front]);
}

int drm_drop_master(int fd) {
    if (fd < 0) {
        errno = EINVAL;
        return -1;
    }
    return drm_ioctl(fd, DRM_IOCTL_DROP_MASTER, NULL);
}

int drm_set_master(int fd) {
    if (fd < 0) {
        errno = EINVAL;
        return -1;
    }
    return drm_ioctl(fd, DRM_IOCTL_SET_MASTER, NULL);
}

void drm_close(struct drm_device *dev) {
    if (!dev) {
        return;
    }
    if (dev->fd >= 0) {
        drm_restore_crtc(dev);
        if (!dev->shared_fd) {
            close(dev->fd);
        }
        dev->fd = -1;
        dev->shared_fd = 0;
    }
    free(dev->modes);
    dev->modes = NULL;
    dev->mode_count = 0;
    dev->preferred_mode_idx = -1;
}

static uint32_t div255_round_u32(uint32_t x) {
    return (x + 128u + ((x + 128u) >> 8)) >> 8;
}

uint32_t drm_argb_premultiply(uint32_t argb) {
    uint32_t a = (argb >> 24) & 0xffu;
    if (a == 0u) {
        return 0u;
    }
    if (a == 255u) {
        return argb;
    }
    uint32_t r = div255_round_u32(((argb >> 16) & 0xffu) * a);
    uint32_t g = div255_round_u32(((argb >> 8) & 0xffu) * a);
    uint32_t b = div255_round_u32((argb & 0xffu) * a);
    return (a << 24) | (r << 16) | (g << 8) | b;
}

void drm_cursor_blit_argb(struct drm_cursor *cur, const uint32_t *argb, uint32_t w, uint32_t h) {
    if (!cur || !cur->map || cur->width == 0 || cur->height == 0) {
        return;
    }
    for (uint32_t y = 0; y < cur->height; y++) {
        uint8_t *row = cur->map + (size_t)y * (size_t)cur->pitch;
        memset(row, 0, (size_t)cur->width * 4u);
    }
    if (!argb || w == 0 || h == 0) {
        return;
    }
    uint32_t cw = w < cur->width ? w : cur->width;
    uint32_t ch = h < cur->height ? h : cur->height;
    for (uint32_t y = 0; y < ch; y++) {
        uint8_t *row = cur->map + (size_t)y * (size_t)cur->pitch;
        uint32_t *dst = (uint32_t *)(void *)row;
        const uint32_t *src = argb + (size_t)y * (size_t)w;
        for (uint32_t x = 0; x < cw; x++) {
            dst[x] = drm_argb_premultiply(src[x]);
        }
    }
}

int drm_cursor_init(struct drm_device *dev, struct drm_cursor *cur) {
    if (!dev || dev->fd < 0 || !cur) {
        errno = EINVAL;
        return -1;
    }
    memset(cur, 0, sizeof(*cur));

    uint32_t cw = 64u;
    uint32_t ch = 64u;
    struct drm_get_cap cap;
    memset(&cap, 0, sizeof(cap));
    cap.capability = DRM_CAP_CURSOR_WIDTH;
    if (drm_ioctl(dev->fd, DRM_IOCTL_GET_CAP, &cap) == 0 && cap.value > 0 && cap.value <= 256u) {
        cw = (uint32_t)cap.value;
    }
    memset(&cap, 0, sizeof(cap));
    cap.capability = DRM_CAP_CURSOR_HEIGHT;
    if (drm_ioctl(dev->fd, DRM_IOCTL_GET_CAP, &cap) == 0 && cap.value > 0 && cap.value <= 256u) {
        ch = (uint32_t)cap.value;
    }

    struct drm_mode_create_dumb creq;
    memset(&creq, 0, sizeof(creq));
    creq.width = cw;
    creq.height = ch;
    creq.bpp = 32;
    if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) < 0) {
        return -1;
    }

    struct drm_mode_map_dumb mreq;
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = creq.handle;
    if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) < 0) {
        struct drm_mode_destroy_dumb dreq = {.handle = creq.handle};
        drm_ioctl(dev->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        return -1;
    }

    void *map = mmap(NULL, (size_t)creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, dev->fd,
                     (off_t)mreq.offset);
    if (map == MAP_FAILED) {
        struct drm_mode_destroy_dumb dreq = {.handle = creq.handle};
        drm_ioctl(dev->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
        return -1;
    }

    memset(map, 0, (size_t)creq.size);
    cur->width = cw;
    cur->height = ch;
    cur->pitch = creq.pitch;
    cur->size = creq.size;
    cur->handle = creq.handle;
    cur->map = (uint8_t *)map;
    cur->use_cursor2 = 1;
    return 0;
}

int drm_cursor_set_image(struct drm_device *dev, struct drm_cursor *cur, const uint32_t *argb,
                         uint32_t w, uint32_t h, int32_t hot_x, int32_t hot_y) {
    if (!dev || dev->fd < 0 || !cur || cur->handle == 0 || !cur->map) {
        errno = EINVAL;
        return -1;
    }
    drm_cursor_blit_argb(cur, argb, w, h);
    cur->hot_x = hot_x;
    cur->hot_y = hot_y;

    if (cur->use_cursor2) {
        struct drm_mode_cursor2 req2;
        memset(&req2, 0, sizeof(req2));
        req2.flags = DRM_MODE_CURSOR_BO;
        req2.crtc_id = dev->crtc_id;
        req2.width = cur->width;
        req2.height = cur->height;
        req2.handle = cur->handle;
        req2.hot_x = hot_x;
        req2.hot_y = hot_y;
        if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_CURSOR2, &req2) == 0) {
            cur->visible = 1;
            return 0;
        }
        if (errno != ENOSYS && errno != ENOTSUP && errno != EINVAL) {
            return -1;
        }
        cur->use_cursor2 = 0;
    }

    struct drm_mode_cursor req;
    memset(&req, 0, sizeof(req));
    req.flags = DRM_MODE_CURSOR_BO;
    req.crtc_id = dev->crtc_id;
    req.width = cur->width;
    req.height = cur->height;
    req.handle = cur->handle;
    if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_CURSOR, &req) < 0) {
        return -1;
    }
    cur->visible = 1;
    return 0;
}

int drm_cursor_move(struct drm_device *dev, struct drm_cursor *cur, int32_t x, int32_t y) {
    if (!dev || dev->fd < 0 || !cur || cur->handle == 0) {
        errno = EINVAL;
        return -1;
    }
    int32_t cx = x - cur->hot_x;
    int32_t cy = y - cur->hot_y;
    if (cur->use_cursor2) {
        struct drm_mode_cursor2 req2;
        memset(&req2, 0, sizeof(req2));
        req2.flags = DRM_MODE_CURSOR_MOVE;
        req2.crtc_id = dev->crtc_id;
        req2.x = cx;
        req2.y = cy;
        req2.hot_x = cur->hot_x;
        req2.hot_y = cur->hot_y;
        if (drm_ioctl(dev->fd, DRM_IOCTL_MODE_CURSOR2, &req2) == 0) {
            return 0;
        }
        if (errno != ENOSYS && errno != ENOTSUP && errno != EINVAL) {
            return -1;
        }
        cur->use_cursor2 = 0;
    }

    struct drm_mode_cursor req;
    memset(&req, 0, sizeof(req));
    req.flags = DRM_MODE_CURSOR_MOVE;
    req.crtc_id = dev->crtc_id;
    req.x = cx;
    req.y = cy;
    return drm_ioctl(dev->fd, DRM_IOCTL_MODE_CURSOR, &req);
}

int drm_cursor_hide(struct drm_device *dev, struct drm_cursor *cur) {
    if (!dev || dev->fd < 0 || !cur) {
        errno = EINVAL;
        return -1;
    }
    int rc;
    if (cur->use_cursor2) {
        struct drm_mode_cursor2 req2;
        memset(&req2, 0, sizeof(req2));
        req2.flags = DRM_MODE_CURSOR_BO;
        req2.crtc_id = dev->crtc_id;
        req2.handle = 0;
        rc = drm_ioctl(dev->fd, DRM_IOCTL_MODE_CURSOR2, &req2);
    } else {
        struct drm_mode_cursor req;
        memset(&req, 0, sizeof(req));
        req.flags = DRM_MODE_CURSOR_BO;
        req.crtc_id = dev->crtc_id;
        req.handle = 0;
        rc = drm_ioctl(dev->fd, DRM_IOCTL_MODE_CURSOR, &req);
    }
    cur->visible = 0;
    return rc;
}

void drm_cursor_destroy(struct drm_device *dev, struct drm_cursor *cur) {
    if (!cur) {
        return;
    }
    if (dev && dev->fd >= 0 && cur->visible) {
        drm_cursor_hide(dev, cur);
    }
    if (cur->map && cur->size > 0) {
        munmap(cur->map, (size_t)cur->size);
    }
    if (dev && dev->fd >= 0 && cur->handle != 0) {
        struct drm_mode_destroy_dumb dreq;
        memset(&dreq, 0, sizeof(dreq));
        dreq.handle = cur->handle;
        drm_ioctl(dev->fd, DRM_IOCTL_MODE_DESTROY_DUMB, &dreq);
    }
    memset(cur, 0, sizeof(*cur));
}
