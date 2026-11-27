#define _GNU_SOURCE

#include "drm.h"

#include <errno.h>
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
    printf("Usage: drmtest [-d DEV] [-c RRGGBB] [-f FRAMES] [-t SECONDS]\n");
    printf("  -d DEV      DRM device path (default: %s)\n", DRM_DEFAULT_DEVICE);
    printf("  -c RRGGBB   Background / solid fill color in hex (default: 1e64c8)\n");
    printf("  -f FRAMES   Double-buffered vblank-synced page-flip test for N frames\n");
    printf("  -t SECONDS  Hold duration after display; 0 waits for SIGINT/SIGTERM\n");
}

/* Sleeps for hold_sec seconds (or indefinitely if 0) while reacting to stop_requested. */
static void wait_hold(int hold_sec) {
    if (hold_sec < 0) {
        return;
    }
    if (hold_sec == 0) {
        while (!stop_requested) {
            pause();
        }
        return;
    }
    struct timespec rem = {.tv_sec = hold_sec, .tv_nsec = 0};
    while (!stop_requested && (rem.tv_sec > 0 || rem.tv_nsec > 0)) {
        struct timespec req = rem;
        rem.tv_sec = 0;
        rem.tv_nsec = 0;
        if (nanosleep(&req, &rem) < 0 && errno != EINTR) {
            break;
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

static int run_single_buffer(struct drm_device *dev, const char *dev_path, uint32_t color,
                             int hold_sec) {
    struct drm_fb fb;
    if (drm_fb_create(dev->fd, dev->mode.hdisplay, dev->mode.vdisplay, &fb) < 0) {
        printf("[ERR] drmtest: dumb buffer allocation failed: %s\n", strerror(errno));
        return 1;
    }

    drm_fb_fill_solid(&fb, color);

    if (drm_set_crtc(dev, &fb) < 0) {
        printf("[ERR] drmtest: modeset failed: %s\n", strerror(errno));
        drm_fb_destroy(dev->fd, &fb);
        return 1;
    }

    printf("[OK] drmtest: %s connector=%u crtc=%u mode=%ux%u@%u color=#%06x\n", dev_path,
           dev->connector_id, dev->crtc_id, dev->mode.hdisplay, dev->mode.vdisplay,
           dev->mode.vrefresh, color);
    fflush(stdout);

    wait_hold(hold_sec);

    drm_restore_crtc(dev);
    drm_fb_destroy(dev->fd, &fb);
    return 0;
}

static int run_double_buffer(struct drm_device *dev, const char *dev_path, uint32_t color,
                             int frames, int hold_sec) {
    struct drm_swapchain sc;
    if (drm_swapchain_init(dev, &sc) < 0) {
        printf("[ERR] drmtest: swapchain init failed: %s\n", strerror(errno));
        return 1;
    }

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    for (int i = 0; i < frames && !stop_requested; i++) {
        struct drm_fb *back = drm_swapchain_back(&sc);
        draw_flip_frame(back, color, i, frames);
        if (drm_swapchain_flip(dev, &sc, FLIP_TIMEOUT_MS) < 0) {
            printf("[ERR] drmtest: page flip %d failed: %s\n", i + 1, strerror(errno));
            drm_restore_crtc(dev);
            drm_swapchain_destroy(dev, &sc);
            return 1;
        }
    }

    clock_gettime(CLOCK_MONOTONIC, &t1);
    long elapsed_ms =
        (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;

    printf("[OK] drmtest: %s completed %llu vblank-synced page flips (%ux%u@%u, seq=%u, %ldms)\n",
           dev_path, (unsigned long long)sc.flip_count, dev->mode.hdisplay, dev->mode.vdisplay,
           dev->mode.vrefresh, sc.last_sequence, elapsed_ms);
    fflush(stdout);

    wait_hold(hold_sec);

    drm_restore_crtc(dev);
    drm_swapchain_destroy(dev, &sc);
    return 0;
}

int main(int argc, char **argv) {
    const char *dev_path = DRM_DEFAULT_DEVICE;
    uint32_t color = DEFAULT_COLOR;
    int frames = 0;
    int hold_sec = -1;
    int hold_set = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            dev_path = argv[++i];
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

    int rc;
    if (frames > 0) {
        rc = run_double_buffer(&dev, dev_path, color, frames, hold_sec);
    } else {
        rc = run_single_buffer(&dev, dev_path, color, hold_sec);
    }

    drm_close(&dev);
    return rc;
}
