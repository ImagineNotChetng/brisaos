#include "compositor.hpp"
#include "output.hpp"

#include <assert.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>

namespace {

struct ClientProbeState {
    struct wl_compositor *compositor;
    struct wl_output *output;
    uint32_t compositor_ver;
    uint32_t output_ver;
    int32_t width;
    int32_t height;
    int32_t refresh_mhz;
    int32_t scale;
    int done_count;
    int frame_cb_fired;
    char make[64];
    char model[64];
    char name[64];
};

void on_output_geometry(void *data, struct wl_output *out, int32_t x, int32_t y, int32_t phys_w,
                        int32_t phys_h, int32_t subpixel, const char *make, const char *model,
                        int32_t transform) {
    (void)out;
    (void)x;
    (void)y;
    (void)phys_w;
    (void)phys_h;
    (void)subpixel;
    (void)transform;
    auto *st = static_cast<ClientProbeState *>(data);
    snprintf(st->make, sizeof(st->make), "%s", make ? make : "");
    snprintf(st->model, sizeof(st->model), "%s", model ? model : "");
}

void on_output_mode(void *data, struct wl_output *out, uint32_t flags, int32_t w, int32_t h,
                    int32_t refresh) {
    (void)out;
    (void)flags;
    auto *st = static_cast<ClientProbeState *>(data);
    st->width = w;
    st->height = h;
    st->refresh_mhz = refresh;
}

void on_output_done(void *data, struct wl_output *out) {
    (void)out;
    auto *st = static_cast<ClientProbeState *>(data);
    st->done_count++;
}

void on_output_scale(void *data, struct wl_output *out, int32_t factor) {
    (void)out;
    auto *st = static_cast<ClientProbeState *>(data);
    st->scale = factor;
}

void on_output_name(void *data, struct wl_output *out, const char *name) {
    (void)out;
    auto *st = static_cast<ClientProbeState *>(data);
    snprintf(st->name, sizeof(st->name), "%s", name ? name : "");
}

void on_output_description(void *data, struct wl_output *out, const char *desc) {
    (void)data;
    (void)out;
    (void)desc;
}

const struct wl_output_listener output_listener = {
    on_output_geometry,
    on_output_mode,
    on_output_done,
    on_output_scale,
    on_output_name,
    on_output_description,
};

void on_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms) {
    (void)time_ms;
    auto *st = static_cast<ClientProbeState *>(data);
    st->frame_cb_fired++;
    wl_callback_destroy(cb);
}

const struct wl_callback_listener frame_listener = {
    on_frame_done,
};

void on_registry_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                        uint32_t version) {
    auto *st = static_cast<ClientProbeState *>(data);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4u ? version : 4u;
        st->compositor_ver = version;
        st->compositor = static_cast<struct wl_compositor *>(
            wl_registry_bind(reg, name, &wl_compositor_interface, v));
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        uint32_t v = version < 4u ? version : 4u;
        st->output_ver = version;
        st->output =
            static_cast<struct wl_output *>(wl_registry_bind(reg, name, &wl_output_interface, v));
        wl_output_add_listener(st->output, &output_listener, st);
    }
}

void on_registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}

const struct wl_registry_listener registry_listener = {
    on_registry_global,
    on_registry_remove,
};

/* Pumps the compositor event loop until pid exits; returns child exit code or -1 on timeout. */
int pump_until_exit(comp::Compositor &comp, pid_t pid) {
    for (int i = 0; i < 400; i++) {
        comp.step(10);
        int status = 0;
        pid_t r = waitpid(pid, &status, WNOHANG);
        if (r == pid) {
            /* Pump a few quick iterations so disconnect events are processed too. */
            for (int k = 0; k < 5; k++) {
                comp.step(2);
            }
            return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
        }
    }
    return -1;
}

uint32_t pixel_at(const comp::HeadlessOutput &out, int32_t x, int32_t y) {
    return out.front_pixels()[static_cast<size_t>(y) * static_cast<size_t>(out.width()) +
                              static_cast<size_t>(x)];
}

void test_compositor_lifecycle_clients_and_input() {
    char tmp_dir[] = "/tmp/winlinux-comp-test-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "TEST-1"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = nullptr;
    cfg.keymap_name = nullptr;
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.duration_sec = 0;
    cfg.open_evdev = false;
    cfg.verbose = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(strcmp(compositor.socket_name(), "wayland-0") == 0);
    assert(strcmp(compositor.runtime_dir(), tmp_dir) == 0);

    char sock_path[320];
    snprintf(sock_path, sizeof(sock_path), "%s/%s", tmp_dir, compositor.socket_name());
    struct stat st;
    assert(stat(sock_path, &st) == 0 && S_ISSOCK(st.st_mode));

    /* 1. Initial frame renders WinLinux backdrop and centered software cursor. */
    assert(compositor.step(0) == 0);
    assert(headless.flip_count() == 1);
    assert(pixel_at(headless, 10, 10) == gfx::Color::rgb(18, 28, 46).to_argb());
    assert(pixel_at(headless, 323, 247) == gfx::Color::rgb(255, 255, 255).to_argb());

    /* 2. Real Wayland client connects over Unix socket, binds globals, creates surface/region. */
    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(10);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        if (wl_display_roundtrip(dpy) < 0) {
            _exit(11);
        }
        if (!probe.compositor || !probe.output || probe.compositor_ver < 4 || probe.output_ver < 4) {
            _exit(12);
        }
        if (wl_display_roundtrip(dpy) < 0) {
            _exit(13);
        }
        if (strcmp(probe.make, "WinLinux") != 0 || strcmp(probe.model, "TEST-1") != 0 ||
            strcmp(probe.name, "TEST-1") != 0 || probe.width != 640 || probe.height != 480 ||
            probe.refresh_mhz != 60000 || probe.scale != 1 || probe.done_count < 1) {
            _exit(14);
        }

        struct wl_surface *surf = wl_compositor_create_surface(probe.compositor);
        struct wl_region *rgn = wl_compositor_create_region(probe.compositor);
        if (!surf || !rgn) {
            _exit(15);
        }
        wl_region_add(rgn, 0, 0, 100, 50);
        wl_surface_set_opaque_region(surf, rgn);
        struct wl_callback *cb = wl_surface_frame(surf);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf);
        if (wl_display_roundtrip(dpy) < 0 || probe.frame_cb_fired != 1) {
            _exit(16);
        }

        wl_region_destroy(rgn);
        wl_surface_destroy(surf);
        wl_output_release(probe.output);
        wl_compositor_destroy(probe.compositor);
        wl_registry_destroy(reg);
        wl_display_roundtrip(dpy);
        wl_display_disconnect(dpy);
        _exit(0);
    }

    assert(pump_until_exit(compositor, child) == 0);
    comp::CompositorStats stats = compositor.stats();
    assert(stats.total_clients == 1);
    assert(stats.active_clients == 0);
    assert(stats.active_surfaces == 0);
    assert(stats.active_regions == 0);

    /* 3. Concurrent crashing client + healthy client: compositor survives and cleans up resources. */
    pid_t crasher = fork();
    assert(crasher >= 0);
    if (crasher == 0) {
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(20);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        if (probe.compositor) {
            struct wl_surface *surf = wl_compositor_create_surface(probe.compositor);
            (void)surf;
            wl_display_flush(dpy);
        }
        /* Exit abruptly without releasing Wayland objects or calling wl_display_disconnect. */
        _exit(0);
    }
    pid_t healthy = fork();
    assert(healthy >= 0);
    if (healthy == 0) {
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(21);
        }
        if (wl_display_roundtrip(dpy) < 0) {
            _exit(22);
        }
        wl_display_disconnect(dpy);
        _exit(0);
    }

    assert(pump_until_exit(compositor, crasher) == 0);
    assert(pump_until_exit(compositor, healthy) == 0);
    stats = compositor.stats();
    assert(stats.total_clients == 3);
    assert(stats.active_clients == 0);
    assert(stats.active_surfaces == 0);

    /* 4. Dynamic output resize notifies bound wl_output clients with updated mode. */
    int ready_pipe[2] = {-1, -1};
    assert(pipe(ready_pipe) == 0);
    pid_t watcher = fork();
    assert(watcher >= 0);
    if (watcher == 0) {
        close(ready_pipe[0]);
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(30);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (probe.width != 640 || probe.height != 480) {
            _exit(31);
        }
        int prev_done = probe.done_count;
        char tok = 'R';
        if (write(ready_pipe[1], &tok, 1) != 1) {
            _exit(32);
        }
        close(ready_pipe[1]);

        while (probe.done_count == prev_done) {
            if (wl_display_dispatch(dpy) < 0) {
                _exit(33);
            }
        }
        int ok = (probe.width == 1024 && probe.height == 768 && probe.refresh_mhz == 75000);
        wl_output_release(probe.output);
        if (probe.compositor) {
            wl_compositor_destroy(probe.compositor);
        }
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(ok ? 0 : 34);
    }
    close(ready_pipe[1]);

    /* Pump compositor until child signals it bound wl_output, then trigger resize. */
    char tok = 0;
    for (int i = 0; i < 200; i++) {
        compositor.step(5);
        struct timeval tv{0, 0};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(ready_pipe[0], &rfds);
        if (select(ready_pipe[0] + 1, &rfds, nullptr, nullptr, &tv) > 0) {
            assert(read(ready_pipe[0], &tok, 1) == 1);
            break;
        }
    }
    close(ready_pipe[0]);
    assert(tok == 'R');

    assert(headless.resize(1024, 768, 75));
    compositor.notify_output_changed();
    assert(pump_until_exit(compositor, watcher) == 0);
    assert(compositor.stats().active_clients == 0);

    /* 5. Synthetic input updates cursor, triggers redraw, and Ctrl+Alt+Backspace stops loop. */
    uint64_t flips_before = headless.flip_count();
    struct gfx_input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = GFX_INPUT_POINTER_MOTION;
    ev.dx = 80;
    ev.dy = -40;
    compositor.feed_input_event(ev);
    assert(compositor.cursor().x() == 400 && compositor.cursor().y() == 200);
    assert(compositor.step(0) == 0);
    assert(headless.flip_count() == flips_before + 1);
    assert(pixel_at(headless, 403, 207) == gfx::Color::rgb(255, 255, 255).to_argb());
    assert(pixel_at(headless, 323, 247) == gfx::Color::rgb(18, 28, 46).to_argb());

    memset(&ev, 0, sizeof(ev));
    ev.type = GFX_INPUT_POINTER_ABS;
    ev.x = 120;
    ev.y = 90;
    compositor.feed_input_event(ev);
    assert(compositor.cursor().x() == 120 && compositor.cursor().y() == 90);

    memset(&ev, 0, sizeof(ev));
    ev.type = GFX_INPUT_KEY;
    ev.code = KEY_BACKSPACE;
    ev.value = 1;
    ev.modifiers = GFX_MOD_CTRL | GFX_MOD_ALT;
    assert(compositor.running());
    compositor.feed_input_event(ev);
    assert(!compositor.running());

    /* 6. Clean destroy unlinks Wayland Unix socket. */
    compositor.destroy();
    assert(stat(sock_path, &st) < 0 && errno == ENOENT);
    rmdir(tmp_dir);
}

void test_custom_socket_name() {
    char tmp_dir[] = "/tmp/winlinux-comp-sock-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(320, 240, 60, "MINI-1"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "winlinux-test-7";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(strcmp(compositor.socket_name(), "winlinux-test-7") == 0);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        struct wl_display *dpy = wl_display_connect("winlinux-test-7");
        if (!dpy) {
            _exit(40);
        }
        int rc = wl_display_roundtrip(dpy) < 0 ? 41 : 0;
        wl_display_disconnect(dpy);
        _exit(rc);
    }

    assert(pump_until_exit(compositor, child) == 0);
    assert(compositor.stats().total_clients == 1);
    compositor.destroy();
    rmdir(tmp_dir);
}

} // namespace

int main() {
    test_compositor_lifecycle_clients_and_input();
    test_custom_socket_name();
    printf("[OK] all compositor unit tests passed\n");
    return 0;
}
