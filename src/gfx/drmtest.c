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

static volatile sig_atomic_t stop_requested = 0;

static void handle_stop(int sig) {
    (void)sig;
    stop_requested = 1;
}

static void usage(void) {
    printf("Usage: drmtest [-d DEV] [-c RRGGBB] [-t SECONDS]\n");
    printf("  -d DEV      DRM device path (default: %s)\n", DRM_DEFAULT_DEVICE);
    printf("  -c RRGGBB   Solid fill color in hex (default: 1e64c8)\n");
    printf("  -t SECONDS  Hold duration in seconds; 0 waits for SIGINT/SIGTERM (default: %d)\n",
           DEFAULT_HOLD_SECONDS);
}

/* Sleeps for hold_sec seconds (or indefinitely if 0) while reacting to stop_requested. */
static void wait_hold(int hold_sec) {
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

int main(int argc, char **argv) {
    const char *dev_path = DRM_DEFAULT_DEVICE;
    uint32_t color = DEFAULT_COLOR;
    int hold_sec = DEFAULT_HOLD_SECONDS;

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
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            char *end = NULL;
            long v = strtol(argv[++i], &end, 10);
            if (!end || *end != '\0' || v < 0 || v > 3600) {
                printf("[ERR] drmtest: invalid duration '%s'\n", argv[i]);
                return 1;
            }
            hold_sec = (int)v;
        } else {
            usage();
            return 1;
        }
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

    struct drm_fb fb;
    if (drm_fb_create(dev.fd, dev.mode.hdisplay, dev.mode.vdisplay, &fb) < 0) {
        printf("[ERR] drmtest: dumb buffer allocation failed: %s\n", strerror(errno));
        drm_close(&dev);
        return 1;
    }

    drm_fb_fill_solid(&fb, color);

    if (drm_set_crtc(&dev, &fb) < 0) {
        printf("[ERR] drmtest: modeset failed: %s\n", strerror(errno));
        drm_fb_destroy(dev.fd, &fb);
        drm_close(&dev);
        return 1;
    }

    printf("[OK] drmtest: %s connector=%u crtc=%u mode=%ux%u@%u color=#%06x\n", dev_path,
           dev.connector_id, dev.crtc_id, dev.mode.hdisplay, dev.mode.vdisplay, dev.mode.vrefresh,
           color);
    fflush(stdout);

    wait_hold(hold_sec);

    drm_restore_crtc(&dev);
    drm_fb_destroy(dev.fd, &fb);
    drm_close(&dev);
    return 0;
}
