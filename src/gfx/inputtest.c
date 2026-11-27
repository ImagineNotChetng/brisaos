#define _GNU_SOURCE

#include "input.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static volatile sig_atomic_t stop_requested = 0;

static void handle_stop(int sig) {
    (void)sig;
    stop_requested = 1;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)(ts.tv_nsec / 1000000L);
}

static void usage(void) {
    printf("Usage: inputtest [-k KEYMAP] [-n MAX_EVENTS] [-t TIMEOUT_MS]\n");
    printf("  -k KEYMAP      Keymap name (us, es, latam) or path (default: /etc/keymap)\n");
    printf("  -n MAX_EVENTS  Stop after printing N normalized events (0 = unlimited)\n");
    printf("  -t TIMEOUT_MS  Stop after TIMEOUT_MS milliseconds (default: 0 = until Ctrl+C)\n");
}

static void print_event(const struct gfx_input_event *ev) {
    switch (ev->type) {
    case GFX_INPUT_KEY:
        printf("KEY code=%u state=%d mods=0x%x cp=U+%04X utf8=%s\n", (unsigned)ev->code, ev->value,
               ev->modifiers, ev->codepoint, ev->utf8[0] ? ev->utf8 : "-");
        break;
    case GFX_INPUT_POINTER_MOTION:
        printf("MOTION dx=%d dy=%d mods=0x%x\n", ev->dx, ev->dy, ev->modifiers);
        break;
    case GFX_INPUT_POINTER_ABS:
        printf("ABS x=%d y=%d norm=%u,%u\n", ev->x, ev->y, ev->abs_x_norm, ev->abs_y_norm);
        break;
    case GFX_INPUT_POINTER_BUTTON:
        printf("BUTTON code=%u state=%d mods=0x%x\n", (unsigned)ev->code, ev->value, ev->modifiers);
        break;
    case GFX_INPUT_POINTER_SCROLL:
        printf("SCROLL dx=%d dy=%d\n", ev->dx, ev->dy);
        break;
    default:
        break;
    }
    fflush(stdout);
}

int main(int argc, char **argv) {
    const char *keymap_name = NULL;
    int max_events = 0;
    int timeout_ms = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "-k") == 0 && i + 1 < argc) {
            keymap_name = argv[++i];
        } else if (strcmp(argv[i], "-n") == 0 && i + 1 < argc) {
            max_events = atoi(argv[++i]);
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            timeout_ms = atoi(argv[++i]);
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

    struct gfx_input in;
    if (gfx_input_init(&in, keymap_name, 1280, 800) < 0) {
        printf("[ERR] inputtest: failed to initialize evdev input (%s)\n", strerror(errno));
        return 1;
    }

    printf("[OK] inputtest: ready (devs=%zu keymap=%s)\n", in.dev_count, in.keymap.name);
    for (size_t i = 0; i < in.dev_count; i++) {
        printf("  %s kinds=0x%x name=%s\n", in.devs[i].path, in.devs[i].kinds, in.devs[i].name);
    }
    fflush(stdout);

    uint64_t deadline = timeout_ms > 0 ? now_ms() + (uint64_t)timeout_ms : 0;
    int seen = 0;

    while (!stop_requested) {
        if (max_events > 0 && seen >= max_events) {
            break;
        }
        int wait = 200;
        if (timeout_ms > 0) {
            uint64_t now = now_ms();
            if (now >= deadline) {
                break;
            }
            uint64_t rem = deadline - now;
            if (rem < (uint64_t)wait) {
                wait = (int)rem;
            }
        }
        if (gfx_input_poll(&in, wait) < 0) {
            break;
        }
        struct gfx_input_event ev;
        while (gfx_input_next(&in, &ev)) {
            print_event(&ev);
            seen++;
            if (max_events > 0 && seen >= max_events) {
                break;
            }
        }
    }

    gfx_input_close(&in);
    return 0;
}
