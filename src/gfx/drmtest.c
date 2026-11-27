#define _GNU_SOURCE

#include "drm.h"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_COLOR 0x001e64c8u
#define DEFAULT_HOLD_SECONDS 3
#define FLIP_TIMEOUT_MS 2000

static volatile sig_atomic_t stop_requested = 0;

static void handle_stop(int sig) {
    (void)sig;
    stop_requested = 1;
}

static void usage(void) {
    printf("Usage: drmtest [-d DEV] [-l] [-m WxH[@HZ]] [-r WxH[@HZ]] [-c RRGGBB] [-f FRAMES] "
           "[-P sw|hw|auto] [-t SECONDS]\n");
    printf("  -d DEV        DRM device path (default: %s)\n", DRM_DEFAULT_DEVICE);
    printf("  -l            List connected output and available display modes\n");
    printf("  -m WxH[@HZ]   Select a specific mode (default: native/preferred)\n");
    printf("  -r WxH[@HZ]   Dynamically switch resolution mid-run via swapchain resize\n");
    printf("  -c RRGGBB     Background / solid fill color in hex (default: 1e64c8)\n");
    printf("  -f FRAMES     Double-buffered vblank-synced page-flip test for N frames\n");
    printf("  -P MODE       Cursor plane test: sw (software), hw (DRM plane), or auto\n");
    printf("  -t SECONDS    Hold duration after display; 0 waits for SIGINT/SIGTERM\n");
}

enum cursor_test_mode {
    CURSOR_TEST_NONE = 0,
    CURSOR_TEST_SW = 1,
    CURSOR_TEST_HW = 2,
    CURSOR_TEST_AUTO = 3,
};

/* Builds a crisp 16x16 straight-alpha ARGB8888 arrow cursor (hotspot 0,0). */
static void build_test_cursor(uint32_t out[16 * 16]) {
    static const char *const art[16] = {
        "##..............",
        "#W#.............",
        "#WW#............",
        "#WWW#...........",
        "#WWWW#..........",
        "#WWWWW#.........",
        "#WWWWWW#........",
        "#WWWWWWW#.......",
        "#WWWWWWWW#......",
        "#WWWWWWWWW#.....",
        "#WWWWW#####.....",
        "#WW#WW#.........",
        "#W#.#WW#........",
        "##..#WW#........",
        ".....#WW#.......",
        "......##........",
    };
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            char ch = art[y][x];
            if (ch == '#') {
                out[y * 16 + x] = 0xff141820u;
            } else if (ch == 'W') {
                out[y * 16 + x] = 0xffffffffu;
            } else {
                out[y * 16 + x] = 0x00000000u;
            }
        }
    }
}

/* Draws a 16x16 opaque/transparent ARGB cursor in software into an XRGB8888 dumb framebuffer. */
static void draw_sw_cursor(struct drm_fb *fb, const uint32_t sprite[16 * 16], int32_t px,
                           int32_t py) {
    if (!fb || !fb->map) {
        return;
    }
    for (int32_t y = 0; y < 16; y++) {
        int32_t dy = py + y;
        if (dy < 0 || (uint32_t)dy >= fb->height) {
            continue;
        }
        uint32_t *row = (uint32_t *)(void *)(fb->map + (size_t)dy * (size_t)fb->pitch);
        for (int32_t x = 0; x < 16; x++) {
            int32_t dx = px + x;
            if (dx < 0 || (uint32_t)dx >= fb->width) {
                continue;
            }
            uint32_t spx = sprite[y * 16 + x];
            if (((spx >> 24) & 0xffu) != 0) {
                row[dx] = spx & 0x00ffffffu;
            }
        }
    }
}

/* Draws a tear-test frame: solid background with a vertical white bar sweeping left-to-right. */
static void draw_flip_frame(struct drm_fb *fb, uint32_t bg_color, int frame, int total_frames) {
    drm_fb_fill_solid(fb, bg_color);
    uint32_t bar_w = fb->width / 16u;
    if (bar_w < 8u) {
        bar_w = 8u;
    }
    if (bar_w > fb->width) {
        bar_w = fb->width;
    }
    uint32_t span = fb->width - bar_w;
    uint32_t bar_x = 0;
    if (total_frames > 1) {
        bar_x = (uint32_t)(((uint64_t)frame * (uint64_t)span) / (uint64_t)(total_frames - 1));
    }
    drm_fb_fill_rect(fb, bar_x, 0, bar_w, fb->height, 0x00ffffffu);
}

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000L);
}

/* Waits for hold_sec (or until SIGINT/SIGTERM if 0), optionally resizing on DRM hotplug. */
static void wait_hold(struct drm_device *dev, struct drm_swapchain *sc, uint32_t color,
                      int hold_sec) {
    if (hold_sec < 0) {
        return;
    }
    int nl_fd = sc ? drm_open_hotplug_socket() : -1;
    uint64_t deadline = hold_sec > 0 ? now_ms() + (uint64_t)hold_sec * 1000ull : 0;

    while (!stop_requested) {
        int timeout = 250;
        if (hold_sec > 0) {
            uint64_t now = now_ms();
            if (now >= deadline) {
                break;
            }
            uint64_t rem = deadline - now;
            if (rem < (uint64_t)timeout) {
                timeout = (int)rem;
            }
        }
        if (nl_fd >= 0) {
            struct pollfd pfd = {.fd = nl_fd, .events = POLLIN, .revents = 0};
            if (poll(&pfd, 1, timeout) > 0 && drm_poll_hotplug(nl_fd) > 0) {
                if (drm_refresh_modes(dev) == 0 && dev->preferred_mode_idx >= 0) {
                    const struct drm_mode_modeinfo *pref = &dev->modes[dev->preferred_mode_idx];
                    if (!drm_modes_equal(pref, &dev->mode)) {
                        if (drm_swapchain_resize(dev, sc, pref, color) == 0) {
                            printf("[OK] drmtest: hotplug resized to %ux%u@%u\n",
                                   dev->mode.hdisplay, dev->mode.vdisplay,
                                   drm_mode_refresh_hz(&dev->mode));
                            fflush(stdout);
                        }
                    }
                }
            }
        } else {
            struct timespec req = {.tv_sec = timeout / 1000,
                                   .tv_nsec = (long)(timeout % 1000) * 1000000L};
            nanosleep(&req, NULL);
        }
    }

    if (nl_fd >= 0) {
        close(nl_fd);
    }
}

static void list_modes(const struct drm_device *dev, const char *dev_path) {
    printf("[OK] drmtest: %s %s-%u (connector=%u, crtc=%u, %ux%u mm, %u modes)\n", dev_path,
           drm_connector_type_name(dev->connector_type), dev->connector_type_id, dev->connector_id,
           dev->crtc_id, dev->mm_width, dev->mm_height, dev->mode_count);
    for (uint32_t i = 0; i < dev->mode_count; i++) {
        const struct drm_mode_modeinfo *m = &dev->modes[i];
        int is_pref = ((int)i == dev->preferred_mode_idx);
        int is_cur = dev->saved_crtc_valid && dev->saved_crtc.mode_valid &&
                     drm_modes_equal(m, &dev->saved_crtc.mode);
        printf("  %ux%u@%u%s%s\n", m->hdisplay, m->vdisplay, drm_mode_refresh_hz(m),
               is_pref ? " (preferred)" : "", is_cur ? " (current)" : "");
    }
}

/* Resolves a "WxH[@HZ]" string against dev->modes and stores the matched mode in *out. */
static int resolve_mode_arg(const struct drm_device *dev, const char *spec,
                            struct drm_mode_modeinfo *out) {
    uint32_t w = 0, h = 0, hz = 0;
    if (drm_parse_mode_spec(spec, &w, &h, &hz) < 0) {
        printf("[ERR] drmtest: invalid mode '%s' (expected WxH or WxH@HZ)\n", spec);
        return -1;
    }
    int idx = drm_find_mode(dev->modes, dev->mode_count, w, h, hz);
    if (idx < 0) {
        printf("[ERR] drmtest: mode '%s' not supported by %s-%u\n", spec,
               drm_connector_type_name(dev->connector_type), dev->connector_type_id);
        return -1;
    }
    *out = dev->modes[idx];
    return 0;
}

static int run_single_buffer(struct drm_device *dev, const char *dev_path, uint32_t color,
                             enum cursor_test_mode cur_mode, int hold_sec) {
    struct drm_fb fb;
    if (drm_fb_create(dev->fd, dev->mode.hdisplay, dev->mode.vdisplay, &fb) < 0) {
        printf("[ERR] drmtest: dumb buffer allocation failed: %s\n", strerror(errno));
        return 1;
    }

    drm_fb_fill_solid(&fb, color);

    uint32_t sprite[16 * 16];
    struct drm_cursor hw_cur;
    memset(&hw_cur, 0, sizeof(hw_cur));
    int hw_active = 0;

    if (cur_mode == CURSOR_TEST_SW) {
        build_test_cursor(sprite);
        draw_sw_cursor(&fb, sprite, 120, 80);
    }

    if (drm_set_crtc(dev, &fb) < 0) {
        printf("[ERR] drmtest: modeset failed: %s\n", strerror(errno));
        drm_fb_destroy(dev->fd, &fb);
        return 1;
    }

    if (cur_mode == CURSOR_TEST_HW || cur_mode == CURSOR_TEST_AUTO) {
        build_test_cursor(sprite);
        if (drm_cursor_init(dev, &hw_cur) == 0 &&
            drm_cursor_set_image(dev, &hw_cur, sprite, 16, 16, 0, 0) == 0 &&
            drm_cursor_move(dev, &hw_cur, 120, 80) == 0 &&
            drm_cursor_move(dev, &hw_cur, 240, 140) == 0) {
            hw_active = 1;
            printf("[OK] drmtest: hardware cursor plane active (%ux%u, pos=240,140)\n", hw_cur.width,
                   hw_cur.height);
        } else {
            drm_cursor_destroy(dev, &hw_cur);
            if (cur_mode == CURSOR_TEST_HW) {
                printf("[ERR] drmtest: hardware cursor plane failed: %s\n", strerror(errno));
                drm_restore_crtc(dev);
                drm_fb_destroy(dev->fd, &fb);
                return 1;
            }
            draw_sw_cursor(&fb, sprite, 120, 80);
            printf("[OK] drmtest: software cursor fallback active (pos=120,80)\n");
        }
    } else if (cur_mode == CURSOR_TEST_SW) {
        printf("[OK] drmtest: software cursor active (pos=120,80)\n");
    }

    printf("[OK] drmtest: %s connector=%u crtc=%u mode=%ux%u@%u color=#%06x\n", dev_path,
           dev->connector_id, dev->crtc_id, dev->mode.hdisplay, dev->mode.vdisplay,
           drm_mode_refresh_hz(&dev->mode), color);
    fflush(stdout);

    wait_hold(dev, NULL, color, hold_sec);

    if (hw_active) {
        drm_cursor_destroy(dev, &hw_cur);
    }
    drm_restore_crtc(dev);
    drm_fb_destroy(dev->fd, &fb);
    return 0;
}

static int run_flips(struct drm_device *dev, struct drm_swapchain *sc, uint32_t color, int frames) {
    for (int i = 0; i < frames && !stop_requested; i++) {
        struct drm_fb *back = drm_swapchain_back(sc);
        draw_flip_frame(back, color, i, frames);
        if (drm_swapchain_flip(dev, sc, FLIP_TIMEOUT_MS) < 0) {
            printf("[ERR] drmtest: page flip %d failed: %s\n", i + 1, strerror(errno));
            return -1;
        }
    }
    return 0;
}

static int run_double_buffer(struct drm_device *dev, const char *dev_path, uint32_t color,
                             int frames, const struct drm_mode_modeinfo *resize_mode,
                             int hold_sec) {
    struct drm_swapchain sc;
    if (drm_swapchain_init(dev, &sc) < 0) {
        printf("[ERR] drmtest: swapchain init failed: %s\n", strerror(errno));
        return 1;
    }

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    if (run_flips(dev, &sc, color, frames) < 0) {
        drm_restore_crtc(dev);
        drm_swapchain_destroy(dev, &sc);
        return 1;
    }

    if (resize_mode && !stop_requested) {
        uint32_t prev_w = dev->mode.hdisplay;
        uint32_t prev_h = dev->mode.vdisplay;
        if (drm_swapchain_resize(dev, &sc, resize_mode, color) < 0) {
            printf("[ERR] drmtest: resolution switch to %ux%u failed: %s\n", resize_mode->hdisplay,
                   resize_mode->vdisplay, strerror(errno));
            drm_restore_crtc(dev);
            drm_swapchain_destroy(dev, &sc);
            return 1;
        }
        if (run_flips(dev, &sc, color, frames) < 0) {
            drm_restore_crtc(dev);
            drm_swapchain_destroy(dev, &sc);
            return 1;
        }
        printf("[OK] drmtest: resized mode from %ux%u to %ux%u@%u (flips=%llu)\n", prev_w, prev_h,
               dev->mode.hdisplay, dev->mode.vdisplay, drm_mode_refresh_hz(&dev->mode),
               (unsigned long long)sc.flip_count);
    }

    clock_gettime(CLOCK_MONOTONIC, &t1);
    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;

    printf("[OK] drmtest: %s completed %llu vblank-synced page flips (%ux%u@%u, seq=%u, %ldms)\n",
           dev_path, (unsigned long long)sc.flip_count, dev->mode.hdisplay, dev->mode.vdisplay,
           drm_mode_refresh_hz(&dev->mode), sc.last_sequence, elapsed_ms);
    fflush(stdout);

    wait_hold(dev, &sc, color, hold_sec);

    drm_restore_crtc(dev);
    drm_swapchain_destroy(dev, &sc);
    return 0;
}

int main(int argc, char **argv) {
    const char *dev_path = DRM_DEFAULT_DEVICE;
    const char *mode_spec = NULL;
    const char *resize_spec = NULL;
    uint32_t color = DEFAULT_COLOR;
    int list_only = 0;
    int frames = 0;
    int hold_sec = -1;
    int hold_set = 0;
    enum cursor_test_mode cur_mode = CURSOR_TEST_NONE;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "-l") == 0) {
            list_only = 1;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            dev_path = argv[++i];
        } else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            mode_spec = argv[++i];
        } else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
            resize_spec = argv[++i];
        } else if (strcmp(argv[i], "-P") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "sw") == 0) {
                cur_mode = CURSOR_TEST_SW;
            } else if (strcmp(m, "hw") == 0) {
                cur_mode = CURSOR_TEST_HW;
            } else if (strcmp(m, "auto") == 0) {
                cur_mode = CURSOR_TEST_AUTO;
            } else {
                printf("[ERR] drmtest: invalid cursor mode '%s' (expected sw, hw, or auto)\n", m);
                return 1;
            }
        } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
            if (drm_parse_color(argv[++i], &color) < 0) {
                printf("[ERR] drmtest: invalid color '%s' (expected RRGGBB)\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "-f") == 0 && i + 1 < argc) {
            char *end = NULL;
            long v = strtol(argv[++i], &end, 10);
            if (!end || *end != '\0' || v < 1 || v > 10000) {
                printf("[ERR] drmtest: invalid frame count '%s'\n", argv[i]);
                return 1;
            }
            frames = (int)v;
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            char *end = NULL;
            long v = strtol(argv[++i], &end, 10);
            if (!end || *end != '\0' || v < 0 || v > 3600) {
                printf("[ERR] drmtest: invalid duration '%s'\n", argv[i]);
                return 1;
            }
            hold_sec = (int)v;
            hold_set = 1;
        } else {
            usage();
            return 1;
        }
    }

    if (resize_spec && frames == 0) {
        frames = 2;
    }
    if (!hold_set) {
        hold_sec = frames > 0 ? -1 : DEFAULT_HOLD_SECONDS;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_stop;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    struct drm_device dev;
    if (drm_open(dev_path, &dev) < 0) {
        printf("[ERR] drmtest: failed to open %s: %s\n", dev_path, strerror(errno));
        return 1;
    }

    if (list_only) {
        list_modes(&dev, dev_path);
        drm_close(&dev);
        return 0;
    }

    if (mode_spec) {
        struct drm_mode_modeinfo selected;
        if (resolve_mode_arg(&dev, mode_spec, &selected) < 0) {
            drm_close(&dev);
            return 1;
        }
        drm_set_mode(&dev, &selected);
    }

    struct drm_mode_modeinfo resize_mode;
    const struct drm_mode_modeinfo *resize_ptr = NULL;
    if (resize_spec) {
        if (resolve_mode_arg(&dev, resize_spec, &resize_mode) < 0) {
            drm_close(&dev);
            return 1;
        }
        resize_ptr = &resize_mode;
    }

    int rc;
    if (frames > 0) {
        rc = run_double_buffer(&dev, dev_path, color, frames, resize_ptr, hold_sec);
    } else {
        rc = run_single_buffer(&dev, dev_path, color, cur_mode, hold_sec);
    }

    drm_close(&dev);
    return rc;
}
