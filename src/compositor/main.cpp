#include "compositor.hpp"
#include "drm_output.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

void usage() {
    printf("Usage: compositor [-d DEV] [-m WxH[@HZ]] [-o [NAME:]WxH[@HZ][+X+Y]] [-S [NAME:]SCALE] "
           "[-P auto|sw|hw] [-k KEYMAP] [-r RATE,DELAY] [-s SOCKET] [-t SECONDS] [-v]\n");
    printf("  -d DEV                   DRM device path (default: %s)\n", DRM_DEFAULT_DEVICE);
    printf("  -m WxH[@HZ]              Select primary display mode (default: native/preferred)\n");
    printf("  -o [NAME:]WxH[@HZ][+X+Y] Per-output mode and/or position (repeatable)\n");
    printf("  -S [NAME:]SCALE          Per-output HiDPI scale: 1/1.25/1.5/2 or 100%%..200%%\n");
    printf("  -P MODE                  Cursor mode: auto (default), sw (software), or hw\n");
    printf("  -k KEYMAP                Keymap name or path (default: /etc/keymap)\n");
    printf("  -r RATE,DELAY            Key repeat rate (keys/s) and delay (ms) (default: 25,400)\n");
    printf("  -s SOCKET                Wayland Unix socket name (default: auto, e.g. wayland-0)\n");
    printf("  -t SECONDS               Exit after SECONDS (default: 0 = until SIGINT/SIGTERM)\n");
    printf("  -v                       Verbose logging of client connections and completed frames\n");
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

bool parse_repeat_arg(const char *s, int32_t *out_rate, int32_t *out_delay) {
    char *sep = nullptr;
    long rate = strtol(s, &sep, 10);
    if (!sep || *sep != ',' || rate < 0 || rate > 200) {
        return false;
    }
    char *end = nullptr;
    long delay = strtol(sep + 1, &end, 10);
    if (!end || *end != '\0' || delay < 50 || delay > 5000) {
        return false;
    }
    *out_rate = (rate == 0) ? -1 : static_cast<int32_t>(rate);
    *out_delay = static_cast<int32_t>(delay);
    return true;
}

} // namespace

int main(int argc, char **argv) {
    const char *dev_path = DRM_DEFAULT_DEVICE;
    const char *mode_spec = nullptr;
    const char *keymap_name = nullptr;
    const char *socket_name = nullptr;
    gfx::CursorMode cursor_mode = gfx::CursorMode::Auto;
    int32_t duration_sec = 0;
    int32_t repeat_rate = 0;
    int32_t repeat_delay = 0;
    bool verbose = false;
    comp::OutputModeSpec out_specs[comp::DRM_MAX_OUTPUTS * 2];
    size_t out_spec_count = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            dev_path = argv[++i];
        } else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            mode_spec = argv[++i];
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            const char *arg = argv[++i];
            if (out_spec_count >= sizeof(out_specs) / sizeof(out_specs[0]) ||
                !comp::parse_output_mode_spec(arg, &out_specs[out_spec_count])) {
                printf("[ERR] compositor: invalid output spec '%s'\n", arg);
                return 1;
            }
            out_spec_count++;
        } else if (strcmp(argv[i], "-S") == 0 && i + 1 < argc) {
            const char *arg = argv[++i];
            if (out_spec_count >= sizeof(out_specs) / sizeof(out_specs[0]) ||
                !comp::parse_output_scale_spec(arg, &out_specs[out_spec_count])) {
                printf("[ERR] compositor: invalid scale spec '%s'\n", arg);
                return 1;
            }
            out_spec_count++;
        } else if (strcmp(argv[i], "-k") == 0 && i + 1 < argc) {
            keymap_name = argv[++i];
        } else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
            if (!parse_repeat_arg(argv[++i], &repeat_rate, &repeat_delay)) {
                printf("[ERR] compositor: invalid repeat '%s' (expected RATE,DELAY)\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            socket_name = argv[++i];
        } else if (strcmp(argv[i], "-P") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "auto") == 0) {
                cursor_mode = gfx::CursorMode::Auto;
            } else if (strcmp(m, "sw") == 0) {
                cursor_mode = gfx::CursorMode::Software;
            } else if (strcmp(m, "hw") == 0) {
                cursor_mode = gfx::CursorMode::Hardware;
            } else {
                printf("[ERR] compositor: invalid cursor mode '%s' (expected auto, sw, or hw)\n",
                       m);
                return 1;
            }
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            if (!parse_int_arg(argv[++i], 0, 3600, &duration_sec)) {
                printf("[ERR] compositor: invalid duration '%s'\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = true;
        } else {
            usage();
            return 1;
        }
    }

    comp::DrmOutputManager drm_mgr;
    if (!drm_mgr.init(dev_path, mode_spec, out_specs, out_spec_count)) {
        return 1;
    }

    comp::CompositorConfig cfg{};
    cfg.socket_name = socket_name;
    cfg.keymap_name = keymap_name;
    cfg.cursor_mode = cursor_mode;
    cfg.duration_sec = duration_sec;
    cfg.repeat_rate = repeat_rate;
    cfg.repeat_delay = repeat_delay;
    cfg.open_evdev = true;
    cfg.verbose = verbose;
    cfg.install_signals = true;

    comp::Compositor compositor;
    if (!compositor.init(drm_mgr.output(0), cfg, drm_mgr.initial_x(0), drm_mgr.initial_y(0),
                         drm_mgr.initial_scale_120(0))) {
        return 1;
    }
    for (size_t i = 1; i < drm_mgr.count(); i++) {
        if (compositor.add_output(drm_mgr.output(i), drm_mgr.initial_x(i), drm_mgr.initial_y(i),
                                  drm_mgr.initial_scale_120(i)) == 0) {
            printf("[ERR] compositor: failed to attach secondary output %zu\n", i);
            compositor.destroy();
            drm_mgr.destroy();
            return 1;
        }
    }

    comp::OutputInfo info = drm_mgr.output(0).info();
    comp::OutputLayoutInfo lay0 = compositor.output_layout(0);
    uint32_t pct0 = (lay0.scale_120 * 100u + 60u) / 120u;
    printf("[OK] compositor: listening on %s (pid=%d dir=%s mode=%dx%d@%u scale=%u%% output=%s "
           "outputs=%zu cursor=%s devs=%zu)\n",
           compositor.socket_name(), static_cast<int>(getpid()), compositor.runtime_dir(),
           info.width, info.height, info.refresh_hz, pct0, info.name, compositor.output_count(),
           info.hw_cursor ? "hw" : "sw", compositor.input_device_count());
    for (size_t i = 0; i < compositor.output_count(); i++) {
        comp::OutputLayoutInfo lay = compositor.output_layout(i);
        uint32_t pct = (lay.scale_120 * 100u + 60u) / 120u;
        if (compositor.output_count() > 1 || lay.x != 0 || lay.y != 0 ||
            lay.scale_120 != comp::SCALE_100) {
            printf("[OK] compositor: output[%zu] %s %dx%d@%u logical=%dx%d pos=%d,%d scale=%u%%\n",
                   i, lay.name, lay.phys_width, lay.phys_height, lay.refresh_hz, lay.width,
                   lay.height, lay.x, lay.y, pct);
        }
    }
    fflush(stdout);

    int rc = compositor.run();
    comp::CompositorStats st = compositor.stats();
    printf("[OK] compositor: exiting (flips=%llu clients=%llu)\n",
           static_cast<unsigned long long>(st.flip_count),
           static_cast<unsigned long long>(st.total_clients));
    fflush(stdout);

    compositor.destroy();
    drm_mgr.destroy();
    return rc;
}
