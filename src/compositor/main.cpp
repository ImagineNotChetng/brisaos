#include "compositor.hpp"
#include "drm_output.hpp"
#include "gbm_output.hpp"
#include "respawn.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

void usage() {
    printf("Usage: compositor [-d DEV] [-m WxH[@HZ]] [-o [NAME:]WxH[@HZ][+X+Y]] [-S [NAME:]SCALE] "
           "[-B auto|gpu|sw] [-P auto|sw|hw] [-k KEYMAP] [-r RATE,DELAY] [-s SOCKET] [-t SECONDS] "
           "[-R] [-v]\n");
    printf("  -d DEV                   DRM device path (default: %s)\n", DRM_DEFAULT_DEVICE);
    printf("  -m WxH[@HZ]              Select primary display mode (default: native/preferred)\n");
    printf("  -o [NAME:]WxH[@HZ][+X+Y] Per-output mode and/or position (repeatable)\n");
    printf("  -S [NAME:]SCALE          Per-output HiDPI scale: 1/1.25/1.5/2 or 100%%..200%%\n");
    printf("  -B BACKEND               Composition backend: auto (default), gpu (Mesa GBM/GLES2), or sw\n");
    printf("  -P MODE                  Cursor mode: auto (default), sw (software), or hw\n");
    printf("  -k KEYMAP                Keymap name or path (default: /etc/keymap)\n");
    printf("  -r RATE,DELAY            Key repeat rate (keys/s) and delay (ms) (default: 25,400)\n");
    printf("  -s SOCKET                Wayland Unix socket name (default: auto, e.g. wayland-0)\n");
    printf("  -t SECONDS               Exit after SECONDS (default: 0 = until SIGINT/SIGTERM)\n");
    printf("  -R                       Restart after a crash, keeping the Wayland socket open\n");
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

enum class BackendMode : uint8_t {
    Auto = 0,
    Gpu = 1,
    Sw = 2,
};

struct Options {
    const char *dev_path = DRM_DEFAULT_DEVICE;
    const char *mode_spec = nullptr;
    const char *keymap_name = nullptr;
    const char *socket_name = nullptr;
    BackendMode backend_mode = BackendMode::Auto;
    gfx::CursorMode cursor_mode = gfx::CursorMode::Auto;
    int32_t duration_sec = 0;
    int32_t repeat_rate = 0;
    int32_t repeat_delay = 0;
    bool verbose = false;
    bool respawn = false;
    bool has_cli_repeat = false;
    bool has_cli_scale = false;
    comp::OutputModeSpec out_specs[comp::DRM_MAX_OUTPUTS * 2];
    size_t out_spec_count = 0;
};

/* Reads saved repeat_rate, repeat_delay, and output scale from ~/.config/brisa/settings.conf. */
bool read_saved_setting_int(const char *key, long min_v, long max_v, int32_t *out) {
    const char *home = getenv("HOME");
    if (!home || home[0] != '/' || !key || !key[0] || !out) {
        return false;
    }
    char path[512];
    int pn = snprintf(path, sizeof(path), "%s/.config/brisa/settings.conf", home);
    if (pn <= 0 || static_cast<size_t>(pn) >= sizeof(path)) {
        return false;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    char line[512];
    size_t klen = strlen(key);
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '#' || *p == ';') continue;
        if (strncmp(p, key, klen) != 0) continue;
        char *q = p + klen;
        while (*q == ' ' || *q == '\t') q++;
        if (*q != '=') continue;
        q++;
        while (*q == ' ' || *q == '\t') q++;
        char *end = nullptr;
        long v = strtol(q, &end, 10);
        if (end != q && (*end == '\0' || *end == '\n' || *end == '\r' || *end == ' ')) {
            if (v >= min_v && v <= max_v) {
                *out = static_cast<int32_t>(v);
                found = true;
            }
        }
        break;
    }
    fclose(f);
    return found;
}

/* Runs one compositor instance; listen_fd >= 0 is the socket inherited from the keeper. */
int run_instance(int listen_fd, void *arg) {
    const Options &opt = *static_cast<const Options *>(arg);
    comp::GbmOutputManager gbm_mgr;
    comp::DrmOutputManager drm_mgr;
    bool using_gpu = false;

    if (opt.backend_mode != BackendMode::Sw) {
        if (gbm_mgr.init(opt.dev_path, opt.mode_spec, opt.out_specs, opt.out_spec_count)) {
            using_gpu = true;
        } else if (opt.backend_mode == BackendMode::Gpu) {
            printf("[ERR] compositor: GPU backend requested (-B gpu) but Mesa GBM/EGL/GLES2 is unavailable\n");
            return 1;
        }
    }
    if (!using_gpu &&
        !drm_mgr.init(opt.dev_path, opt.mode_spec, opt.out_specs, opt.out_spec_count)) {
        return 1;
    }

    size_t out_count = using_gpu ? gbm_mgr.count() : drm_mgr.count();
    auto get_output = [&](size_t i) -> comp::Output {
        return using_gpu ? gbm_mgr.output(i) : drm_mgr.output(i);
    };
    auto get_init_x = [&](size_t i) -> int32_t {
        return using_gpu ? gbm_mgr.initial_x(i) : drm_mgr.initial_x(i);
    };
    auto get_init_y = [&](size_t i) -> int32_t {
        return using_gpu ? gbm_mgr.initial_y(i) : drm_mgr.initial_y(i);
    };
    auto get_init_scale = [&](size_t i) -> uint32_t {
        return using_gpu ? gbm_mgr.initial_scale_120(i) : drm_mgr.initial_scale_120(i);
    };
    auto destroy_managers = [&]() {
        if (using_gpu) {
            gbm_mgr.destroy();
        } else {
            drm_mgr.destroy();
        }
    };

    comp::CompositorConfig cfg{};
    cfg.socket_name = opt.socket_name;
    cfg.keymap_name = opt.keymap_name;
    cfg.cursor_mode = opt.cursor_mode;
    cfg.duration_sec = opt.duration_sec;
    cfg.repeat_rate = opt.repeat_rate;
    cfg.repeat_delay = opt.repeat_delay;
    if (!opt.has_cli_repeat) {
        int32_t saved_rate = 0;
        int32_t saved_delay = 0;
        if (read_saved_setting_int("input.repeat_rate", 10, 60, &saved_rate)) {
            cfg.repeat_rate = saved_rate;
        }
        if (read_saved_setting_int("input.repeat_delay", 150, 800, &saved_delay)) {
            cfg.repeat_delay = saved_delay;
        }
    }
    cfg.open_evdev = true;
    cfg.verbose = opt.verbose;
    cfg.install_signals = true;
    cfg.use_listen_fd = listen_fd >= 0;
    cfg.listen_fd = listen_fd;

    comp::Compositor compositor;
    if (!compositor.init(get_output(0), cfg, get_init_x(0), get_init_y(0), get_init_scale(0))) {
        destroy_managers();
        return 1;
    }
    for (size_t i = 1; i < out_count; i++) {
        if (compositor.add_output(get_output(i), get_init_x(i), get_init_y(i),
                                  get_init_scale(i)) == 0) {
            printf("[ERR] compositor: failed to attach secondary output %zu\n", i);
            compositor.destroy();
            destroy_managers();
            return 1;
        }
    }
    if (!opt.has_cli_scale) {
        int32_t global_pct = 0;
        bool has_global = read_saved_setting_int("display.scale_pct", 100, 200, &global_pct);
        for (size_t i = 0; i < compositor.output_count(); i++) {
            comp::OutputLayoutInfo lay = compositor.output_layout(i);
            char skey[80];
            snprintf(skey, sizeof(skey), "display.scale_%s", lay.name);
            int32_t pct = 0;
            if (!read_saved_setting_int(skey, 100, 200, &pct)) {
                if (!has_global) continue;
                pct = global_pct;
            }
            uint32_t sc120 = static_cast<uint32_t>((pct * 120 + 50) / 100);
            if (sc120 >= comp::SCALE_100 && sc120 <= 480u && sc120 != lay.scale_120) {
                compositor.set_output_scale(lay.id, sc120);
            }
        }
    }

    compositor.attach_vt(STDIN_FILENO);

    comp::OutputInfo info = get_output(0).info();
    comp::OutputLayoutInfo lay0 = compositor.output_layout(0);
    uint32_t pct0 = (lay0.scale_120 * 100u + 60u) / 120u;
    const char *backend_tag = using_gpu ? "gpu" : "sw";
    printf("[OK] compositor: listening on %s (pid=%d dir=%s mode=%dx%d@%u scale=%u%% output=%s "
           "outputs=%zu backend=%s%s%s%s cursor=%s devs=%zu vt=%d)\n",
           compositor.socket_name(), static_cast<int>(getpid()), compositor.runtime_dir(),
           info.width, info.height, info.refresh_hz, pct0, info.name, compositor.output_count(),
           backend_tag, using_gpu && gbm_mgr.renderer_name()[0] ? "(" : "",
           using_gpu && gbm_mgr.renderer_name()[0] ? gbm_mgr.renderer_name() : "",
           using_gpu && gbm_mgr.renderer_name()[0] ? ")" : "", info.hw_cursor ? "hw" : "sw",
           compositor.input_device_count(), compositor.vt_number());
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
    destroy_managers();
    return rc;
}

} // namespace

int main(int argc, char **argv) {
    Options opt;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            opt.dev_path = argv[++i];
        } else if (strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            opt.mode_spec = argv[++i];
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            const char *arg = argv[++i];
            if (opt.out_spec_count >= sizeof(opt.out_specs) / sizeof(opt.out_specs[0]) ||
                !comp::parse_output_mode_spec(arg, &opt.out_specs[opt.out_spec_count])) {
                printf("[ERR] compositor: invalid output spec '%s'\n", arg);
                return 1;
            }
            opt.out_spec_count++;
        } else if (strcmp(argv[i], "-S") == 0 && i + 1 < argc) {
            const char *arg = argv[++i];
            if (opt.out_spec_count >= sizeof(opt.out_specs) / sizeof(opt.out_specs[0]) ||
                !comp::parse_output_scale_spec(arg, &opt.out_specs[opt.out_spec_count])) {
                printf("[ERR] compositor: invalid scale spec '%s'\n", arg);
                return 1;
            }
            opt.out_spec_count++;
            opt.has_cli_scale = true;
        } else if (strcmp(argv[i], "-k") == 0 && i + 1 < argc) {
            opt.keymap_name = argv[++i];
        } else if (strcmp(argv[i], "-r") == 0 && i + 1 < argc) {
            if (!parse_repeat_arg(argv[++i], &opt.repeat_rate, &opt.repeat_delay)) {
                printf("[ERR] compositor: invalid repeat '%s' (expected RATE,DELAY)\n", argv[i]);
                return 1;
            }
            opt.has_cli_repeat = true;
        } else if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            opt.socket_name = argv[++i];
        } else if (strcmp(argv[i], "-B") == 0 && i + 1 < argc) {
            const char *b = argv[++i];
            if (strcmp(b, "auto") == 0) {
                opt.backend_mode = BackendMode::Auto;
            } else if (strcmp(b, "gpu") == 0) {
                opt.backend_mode = BackendMode::Gpu;
            } else if (strcmp(b, "sw") == 0) {
                opt.backend_mode = BackendMode::Sw;
            } else {
                printf("[ERR] compositor: invalid backend '%s' (expected auto, gpu, or sw)\n", b);
                return 1;
            }
        } else if (strcmp(argv[i], "-P") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "auto") == 0) {
                opt.cursor_mode = gfx::CursorMode::Auto;
            } else if (strcmp(m, "sw") == 0) {
                opt.cursor_mode = gfx::CursorMode::Software;
            } else if (strcmp(m, "hw") == 0) {
                opt.cursor_mode = gfx::CursorMode::Hardware;
            } else {
                printf("[ERR] compositor: invalid cursor mode '%s' (expected auto, sw, or hw)\n",
                       m);
                return 1;
            }
        } else if (strcmp(argv[i], "-t") == 0 && i + 1 < argc) {
            if (!parse_int_arg(argv[++i], 0, 3600, &opt.duration_sec)) {
                printf("[ERR] compositor: invalid duration '%s'\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "-R") == 0) {
            opt.respawn = true;
        } else if (strcmp(argv[i], "-v") == 0) {
            opt.verbose = true;
        } else {
            usage();
            return 1;
        }
    }

    if (opt.respawn) {
        return comp::run_respawning(opt.socket_name, run_instance, &opt);
    }
    return run_instance(-1, &opt);
}
