#include "canvas.hpp"
#include "cursor.hpp"
#include "demo_scene.hpp"
#include "drm.h"
#include "input.h"

#include <errno.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

namespace {

constexpr int FLIP_TIMEOUT_MS = 2000;
constexpr int IDLE_POLL_MS = 50;

volatile sig_atomic_t stop_requested = 0;

void handle_stop(int sig) {
    (void)sig;
    stop_requested = 1;
}

uint64_t now_ms() {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        return 0;
    }
    return static_cast<uint64_t>(ts.tv_sec) * 1000ull +
           static_cast<uint64_t>(ts.tv_nsec / 1000000L);
}

void sleep_ms(int ms) {
    if (ms <= 0) {
        return;
    }
    struct timespec req;
    req.tv_sec = ms / 1000;
    req.tv_nsec = static_cast<long>(ms % 1000) * 1000000L;
    nanosleep(&req, nullptr);
}

void usage() {
    printf("Usage: gfxdemo [-d DEV] [-m WxH[@HZ]] [-P auto|sw|hw] [-k KEYMAP] [-x X] [-y Y] "
           "[-t SECONDS] [-v]\n");
    printf("  -d DEV        DRM device path (default: %s)\n", DRM_DEFAULT_DEVICE);
    printf("  -m WxH[@HZ]   Select display mode (default: native/preferred)\n");
    printf("  -P MODE       Cursor mode: auto (default), sw (software), or hw (DRM plane)\n");
    printf("  -k KEYMAP     Keymap name or path (default: /etc/keymap)\n");
    printf("  -x X          Initial pointer X coordinate (default: screen center)\n");
    printf("  -y Y          Initial pointer Y coordinate (default: screen center)\n");
    printf("  -t SECONDS    Exit after SECONDS (default: 0 = until Esc/Q/SIGINT)\n");
    printf("  -v            Log completed vblank-synced frames to stdout\n");
}

bool parse_int_arg(const char *s, int32_t min_v, int32_t max_v, int32_t *out) {
    char *end = nullptr;
    long v = strtol(s, &end, 10);
    if (!end || *end != '\0' || v < min_v || v > max_v) {
        return false;
    }
    *out = static_cast<int32_t>(v);
    return true;
}

/* Drains normalized evdev events into cursor and demo state; returns true if visuals changed. */
bool process_input_events(struct gfx_input *in, gfx::Cursor &cursor, gfx::DemoState &state) {
    bool changed = false;
    struct gfx_input_event ev;
    while (gfx_input_next(in, &ev)) {
        switch (ev.type) {
        case GFX_INPUT_POINTER_MOTION: {
            int32_t ox = cursor.x();
            int32_t oy = cursor.y();
            cursor.move_by(ev.dx, ev.dy);
            if (cursor.x() != ox || cursor.y() != oy) {
                state.mouse_x = cursor.x();
                state.mouse_y = cursor.y();
                changed = true;
            }
            break;
        }
        case GFX_INPUT_POINTER_ABS: {
            int32_t ox = cursor.x();
            int32_t oy = cursor.y();
            cursor.move_to(ev.x, ev.y);
            if (cursor.x() != ox || cursor.y() != oy) {
                state.mouse_x = cursor.x();
                state.mouse_y = cursor.y();
                changed = true;
            }
            break;
        }
        case GFX_INPUT_POINTER_BUTTON:
            if (ev.code == BTN_LEFT) {
                bool down = (ev.value != 0);
                if (down != state.button_down) {
                    state.button_down = down;
                    changed = true;
                }
            }
            break;
        case GFX_INPUT_KEY:
            if (ev.value == 1) {
                if (ev.code == KEY_ESC ||
                    (ev.code == KEY_Q && (ev.modifiers & (GFX_MOD_CTRL | GFX_MOD_ALT)) == 0)) {
                    stop_requested = 1;
                    return changed;
                }
                unsigned char c0 = static_cast<unsigned char>(ev.utf8[0]);
                if (c0 >= 0x20u && c0 != 0x7fu) {
                    snprintf(state.last_key, sizeof(state.last_key), "%s", ev.utf8);
                    changed = true;
                }
            }
            break;
        default:
            break;
        }
    }
    return changed;
}

} // namespace

int main(int argc, char **argv) {
    const char *dev_path = DRM_DEFAULT_DEVICE;
    const char *mode_spec = nullptr;
    const char *keymap_name = nullptr;
    gfx::CursorMode cursor_mode = gfx::CursorMode::Auto;
    bool have_init_x = false;
    bool have_init_y = false;
    int32_t init_x = 0;
    int32_t init_y = 0;
    int32_t duration_sec = 0;
    bool verbose = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            dev_path = argv[++i];
        } else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            mode_spec = argv[++i];
        } else if (strcmp(argv[i], "-k") == 0 && i + 1 < argc) {
            keymap_name = argv[++i];
        } else if (strcmp(argv[i], "-P") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "auto") == 0) {
                cursor_mode = gfx::CursorMode::Auto;
            } else if (strcmp(m, "sw") == 0) {
                cursor_mode = gfx::CursorMode::Software;
            } else if (strcmp(m, "hw") == 0) {
                cursor_mode = gfx::CursorMode::Hardware;
            } else {
                printf("[ERR] gfxdemo: invalid cursor mode '%s' (expected auto, sw, or hw)\n", m);
                return 1;
            }
        } else if (strcmp(argv[i], "-x") == 0 && i + 1 < argc) {
            if (!parse_int_arg(argv[++i], 0, 16384, &init_x)) {
                printf("[ERR] gfxdemo: invalid X coordinate '%s'\n", argv[i]);
                return 1;
            }
            have_init_x = true;
        } else if (strcmp(argv[i], "-y") == 0 && i + 1 < argc) {
            if (!parse_int_arg(argv[++i], 0, 16384, &init_y)) {
                printf("[ERR] gfxdemo: invalid Y coordinate '%s'\n", argv[i]);
                return 1;
            }
            have_init_y = true;
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            if (!parse_int_arg(argv[++i], 0, 3600, &duration_sec)) {
                printf("[ERR] gfxdemo: invalid duration '%s'\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = true;
        } else {
            usage();
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_stop;
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    gfx::DemoFonts fonts;
    if (!fonts.load()) {
        printf("[ERR] gfxdemo: failed to load UI fonts from /usr/share/fonts\n");
        return 1;
    }

    struct drm_device dev;
    if (drm_open(dev_path, &dev) < 0) {
        printf("[ERR] gfxdemo: failed to open %s: %s\n", dev_path, strerror(errno));
        return 1;
    }

    if (mode_spec) {
        uint32_t mw = 0, mh = 0, mhz = 0;
        if (drm_parse_mode_spec(mode_spec, &mw, &mh, &mhz) < 0) {
            printf("[ERR] gfxdemo: invalid mode '%s' (expected WxH or WxH@HZ)\n", mode_spec);
            drm_close(&dev);
            return 1;
        }
        int idx = drm_find_mode(dev.modes, dev.mode_count, mw, mh, mhz);
        if (idx < 0) {
            printf("[ERR] gfxdemo: mode '%s' not supported\n", mode_spec);
            drm_close(&dev);
            return 1;
        }
        drm_set_mode(&dev, &dev.modes[idx]);
    }

    struct drm_swapchain sc;
    if (drm_swapchain_init(&dev, &sc) < 0) {
        printf("[ERR] gfxdemo: swapchain init failed: %s\n", strerror(errno));
        drm_close(&dev);
        return 1;
    }

    int32_t screen_w = static_cast<int32_t>(dev.mode.hdisplay);
    int32_t screen_h = static_cast<int32_t>(dev.mode.vdisplay);

    gfx::Cursor cursor(screen_w, screen_h);
    cursor.move_to(have_init_x ? init_x : screen_w / 2, have_init_y ? init_y : screen_h / 2);
    if (!cursor.attach_drm(&dev, cursor_mode)) {
        printf("[ERR] gfxdemo: hardware cursor plane unavailable\n");
        drm_restore_crtc(&dev);
        drm_swapchain_destroy(&dev, &sc);
        drm_close(&dev);
        return 1;
    }

    struct gfx_input in;
    if (gfx_input_init(&in, keymap_name, screen_w, screen_h) < 0) {
        printf("[ERR] gfxdemo: failed to initialize evdev input: %s\n", strerror(errno));
        cursor.detach_drm();
        drm_restore_crtc(&dev);
        drm_swapchain_destroy(&dev, &sc);
        drm_close(&dev);
        return 1;
    }

    int nl_fd = drm_open_hotplug_socket();

    gfx::DemoState state;
    memset(&state, 0, sizeof(state));
    state.screen_w = screen_w;
    state.screen_h = screen_h;
    state.refresh_hz = drm_mode_refresh_hz(&dev.mode);
    state.mouse_x = cursor.x();
    state.mouse_y = cursor.y();
    state.button_down = false;
    state.hw_cursor = cursor.using_hardware();

    uint64_t start_ms = now_ms();
    uint64_t deadline = duration_sec > 0 ? start_ms + static_cast<uint64_t>(duration_sec) * 1000ull
                                         : 0;
    bool dirty = true;
    bool ready_printed = false;
    int exit_rc = 0;

    while (!stop_requested) {
        if (deadline > 0 && now_ms() >= deadline) {
            break;
        }

        if (gfx_input_poll(&in, 0) < 0 && errno != EINTR) {
            printf("[ERR] gfxdemo: input poll failed: %s\n", strerror(errno));
            exit_rc = 1;
            break;
        }
        if (process_input_events(&in, cursor, state)) {
            dirty = true;
        }
        if (stop_requested) {
            break;
        }

        if (nl_fd >= 0 && drm_poll_hotplug(nl_fd) > 0) {
            if (drm_refresh_modes(&dev) == 0 && dev.preferred_mode_idx >= 0) {
                const struct drm_mode_modeinfo *pref = &dev.modes[dev.preferred_mode_idx];
                if (!drm_modes_equal(pref, &dev.mode) &&
                    drm_swapchain_resize(&dev, &sc, pref, 0x00121c2eu) == 0) {
                    state.screen_w = static_cast<int32_t>(dev.mode.hdisplay);
                    state.screen_h = static_cast<int32_t>(dev.mode.vdisplay);
                    state.refresh_hz = drm_mode_refresh_hz(&dev.mode);
                    gfx_input_set_screen_size(&in, state.screen_w, state.screen_h);
                    cursor.set_bounds(state.screen_w, state.screen_h);
                    state.mouse_x = cursor.x();
                    state.mouse_y = cursor.y();
                    dirty = true;
                }
            }
        }

        if (dirty) {
            struct drm_fb *back = drm_swapchain_back(&sc);
            gfx::Canvas canvas(reinterpret_cast<uint32_t *>(back->map),
                               static_cast<int32_t>(back->width),
                               static_cast<int32_t>(back->height), back->pitch);
            gfx::demo_render_frame(canvas, fonts, state, &cursor);
            if (drm_swapchain_flip(&dev, &sc, FLIP_TIMEOUT_MS) < 0) {
                if (stop_requested) {
                    break;
                }
                printf("[ERR] gfxdemo: page flip failed: %s\n", strerror(errno));
                exit_rc = 1;
                break;
            }
            dirty = false;

            gfx::Rect win = gfx::demo_window_rect(state.screen_w, state.screen_h, state.mouse_x,
                                                  state.mouse_y);
            if (!ready_printed) {
                printf("[OK] gfxdemo: ready (mode=%dx%d@%u cursor=%s pos=%d,%d win=%d,%d "
                       "devs=%zu)\n",
                       state.screen_w, state.screen_h, state.refresh_hz,
                       state.hw_cursor ? "hw" : "sw", state.mouse_x, state.mouse_y, win.x, win.y,
                       in.dev_count);
                fflush(stdout);
                ready_printed = true;
            }
            if (verbose) {
                printf("[FRAME] flips=%llu pos=%d,%d win=%d,%d btn=%d\n",
                       static_cast<unsigned long long>(sc.flip_count), state.mouse_x,
                       state.mouse_y, win.x, win.y, state.button_down ? 1 : 0);
                fflush(stdout);
            }
            continue;
        }

        int wait = IDLE_POLL_MS;
        if (deadline > 0) {
            uint64_t now = now_ms();
            if (now >= deadline) {
                break;
            }
            uint64_t rem = deadline - now;
            if (rem < static_cast<uint64_t>(wait)) {
                wait = static_cast<int>(rem);
            }
        }
        if (in.dev_count > 0 || in.hotplug_fd >= 0) {
            gfx_input_poll(&in, wait);
        } else {
            sleep_ms(wait);
        }
    }

    uint64_t elapsed_ms = now_ms() - start_ms;
    printf("[OK] gfxdemo: exiting (flips=%llu, %llums)\n",
           static_cast<unsigned long long>(sc.flip_count),
           static_cast<unsigned long long>(elapsed_ms));
    fflush(stdout);

    if (nl_fd >= 0) {
        close(nl_fd);
    }
    gfx_input_close(&in);
    cursor.detach_drm();
    drm_restore_crtc(&dev);
    drm_swapchain_destroy(&dev, &sc);
    drm_close(&dev);
    return exit_rc;
}
