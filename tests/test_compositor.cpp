#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "compositor.hpp"
#include "drm_output.hpp"
#include "gbm_output.hpp"
#include "output.hpp"
#include "region.hpp"
#include "respawn.hpp"
#include "xkb_keymap.hpp"

#include <assert.h>
#include <errno.h>
#include <fractional-scale-v1-client-protocol.h>
#include <limits.h>
#include <linux-dmabuf-v1-client-protocol.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <viewporter-client-protocol.h>
#include <wayland-client.h>
#include <wlr-layer-shell-unstable-v1-client-protocol.h>
#include <xdg-decoration-unstable-v1-client-protocol.h>
#include <xdg-output-unstable-v1-client-protocol.h>
#include <xdg-shell-client-protocol.h>
#include <xkbcommon/xkbcommon.h>

namespace {

struct ClientProbeState {
    struct wl_compositor *compositor;
    struct wl_output *output;
    struct wl_shm *shm;
    uint32_t compositor_ver;
    uint32_t output_ver;
    uint32_t shm_ver;
    bool has_argb8888;
    bool has_xrgb8888;
    int32_t width;
    int32_t height;
    int32_t refresh_mhz;
    int32_t scale;
    int done_count;
    int frame_cb_fired;
    uint32_t last_frame_time;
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

void on_shm_format(void *data, struct wl_shm *shm, uint32_t format) {
    (void)shm;
    auto *st = static_cast<ClientProbeState *>(data);
    if (format == WL_SHM_FORMAT_ARGB8888) {
        st->has_argb8888 = true;
    } else if (format == WL_SHM_FORMAT_XRGB8888) {
        st->has_xrgb8888 = true;
    }
}

const struct wl_shm_listener shm_listener = {
    on_shm_format,
};

void on_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms) {
    auto *st = static_cast<ClientProbeState *>(data);
    st->frame_cb_fired++;
    st->last_frame_time = time_ms;
    wl_callback_destroy(cb);
}

const struct wl_callback_listener frame_listener = {
    on_frame_done,
};

void on_buffer_release(void *data, struct wl_buffer *buf) {
    (void)buf;
    auto *count = static_cast<int *>(data);
    (*count)++;
}

const struct wl_buffer_listener buffer_listener = {
    on_buffer_release,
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
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        uint32_t v = version < 1u ? version : 1u;
        st->shm_ver = version;
        st->shm = static_cast<struct wl_shm *>(wl_registry_bind(reg, name, &wl_shm_interface, v));
        wl_shm_add_listener(st->shm, &shm_listener, st);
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
            for (int k = 0; k < 5; k++) {
                comp.step(2);
            }
            return WIFEXITED(status) ? WEXITSTATUS(status) : -2;
        }
    }
    return -1;
}

/* Pumps the compositor until one token byte arrives on pipe_fd; returns token or 0 on timeout. */
char pump_until_token(comp::Compositor &comp, int pipe_fd) {
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        struct timeval tv{0, 0};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(pipe_fd, &rfds);
        if (select(pipe_fd + 1, &rfds, nullptr, nullptr, &tv) > 0) {
            char tok = 0;
            if (read(pipe_fd, &tok, 1) == 1) {
                comp.step(0);
                return tok;
            }
            return 0;
        }
    }
    return 0;
}

bool send_token(int fd, char tok) {
    return write(fd, &tok, 1) == 1;
}

bool wait_token(int fd, char expected) {
    char c = 0;
    return read(fd, &c, 1) == 1 && c == expected;
}

int create_shm_fd(size_t size) {
    int fd = memfd_create("brisa-test-shm", MFD_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    if (ftruncate(fd, static_cast<off_t>(size)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

void fill_u32(uint32_t *dst, size_t count, uint32_t val) {
    for (size_t i = 0; i < count; i++) {
        dst[i] = val;
    }
}

bool wait_frame_cb(struct wl_display *dpy, ClientProbeState &probe, int target) {
    while (probe.frame_cb_fired < target) {
        if (wl_display_dispatch(dpy) < 0) {
            return false;
        }
    }
    return true;
}

uint32_t pixel_at(const comp::HeadlessOutput &out, int32_t x, int32_t y) {
    return out.front_pixels()[static_cast<size_t>(y) * static_cast<size_t>(out.width()) +
                              static_cast<size_t>(x)];
}

void test_compositor_lifecycle_clients_and_input() {
    char tmp_dir[] = "/tmp/brisa-comp-test-XXXXXX";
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

    /* 1. Initial frame renders BrisaOS backdrop and centered software cursor. */
    assert(compositor.step(0) == 0);
    assert(headless.flip_count() == 1);
    assert(pixel_at(headless, 10, 10) == gfx::Color::rgb(18, 28, 46).to_argb());
    assert(pixel_at(headless, 323, 247) == gfx::Color::rgb(255, 255, 255).to_argb());

    /* 2. Real Wayland client binds wl_compositor, wl_output, wl_shm; frame cb is double-buffered. */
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
        if (!probe.compositor || !probe.output || !probe.shm || probe.compositor_ver < 4 ||
            probe.output_ver < 4 || probe.shm_ver < 1) {
            _exit(12);
        }
        if (wl_display_roundtrip(dpy) < 0) {
            _exit(13);
        }
        if (!probe.has_argb8888 || !probe.has_xrgb8888 || strcmp(probe.make, "BrisaOS") != 0 ||
            strcmp(probe.model, "TEST-1") != 0 || strcmp(probe.name, "TEST-1") != 0 ||
            probe.width != 640 || probe.height != 480 || probe.refresh_mhz != 60000 ||
            probe.scale != 1 || probe.done_count < 1) {
            _exit(14);
        }

        struct wl_surface *surf = wl_compositor_create_surface(probe.compositor);
        struct wl_region *rgn = wl_compositor_create_region(probe.compositor);
        if (!surf || !rgn) {
            _exit(15);
        }
        wl_region_add(rgn, 0, 0, 100, 50);
        wl_surface_set_opaque_region(surf, rgn);

        /* Frame callback must NOT fire before wl_surface.commit(). */
        struct wl_callback *cb = wl_surface_frame(surf);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        if (wl_display_roundtrip(dpy) < 0 || probe.frame_cb_fired != 0) {
            _exit(16);
        }
        wl_surface_commit(surf);
        if (!wait_frame_cb(dpy, probe, 1) || probe.frame_cb_fired != 1) {
            _exit(17);
        }

        wl_region_destroy(rgn);
        wl_surface_destroy(surf);
        wl_shm_destroy(probe.shm);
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
    assert(stats.mapped_surfaces == 0);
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
        if (!send_token(ready_pipe[1], 'R')) {
            _exit(32);
        }
        close(ready_pipe[1]);

        while (probe.done_count == prev_done) {
            if (wl_display_dispatch(dpy) < 0) {
                _exit(33);
            }
        }
        int ok = (probe.width == 1024 && probe.height == 768 && probe.refresh_mhz == 75000);
        if (probe.shm) {
            wl_shm_destroy(probe.shm);
        }
        wl_output_release(probe.output);
        if (probe.compositor) {
            wl_compositor_destroy(probe.compositor);
        }
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(ok ? 0 : 34);
    }
    close(ready_pipe[1]);

    assert(pump_until_token(compositor, ready_pipe[0]) == 'R');
    close(ready_pipe[0]);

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

void test_shm_buffers_alpha_damage_and_resize() {
    char tmp_dir[] = "/tmp/brisa-comp-shm-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "SHM-1"));

    comp::CompositorConfig cfg{};
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);

    int c2p[2] = {-1, -1};
    int p2c[2] = {-1, -1};
    assert(pipe(c2p) == 0 && pipe(p2c) == 0);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(c2p[0]);
        close(p2c[1]);

        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(50);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (!probe.compositor || !probe.shm || !probe.has_argb8888 || !probe.has_xrgb8888) {
            _exit(51);
        }

        struct wl_surface *surf1 = wl_compositor_create_surface(probe.compositor);
        if (!surf1) {
            _exit(52);
        }

        /* Step A: double-buffered attach + pending replacement + XRGB8888 X-byte normalization. */
        const int32_t w1 = 120;
        const int32_t h1 = 80;
        const int32_t stride1 = w1 * 4;
        const size_t buf1_bytes = static_cast<size_t>(stride1) * static_cast<size_t>(h1);
        int fd1 = create_shm_fd(buf1_bytes * 2u);
        if (fd1 < 0) {
            _exit(53);
        }
        auto *map1 = static_cast<uint32_t *>(
            mmap(nullptr, buf1_bytes * 2u, PROT_READ | PROT_WRITE, MAP_SHARED, fd1, 0));
        if (map1 == MAP_FAILED) {
            _exit(54);
        }
        fill_u32(map1, static_cast<size_t>(w1) * static_cast<size_t>(h1), 0x421166ccu);
        fill_u32(map1 + static_cast<size_t>(w1) * static_cast<size_t>(h1),
                 static_cast<size_t>(w1) * static_cast<size_t>(h1), 0x33aa5522u);

        struct wl_shm_pool *pool1 =
            wl_shm_create_pool(probe.shm, fd1, static_cast<int32_t>(buf1_bytes * 2u));
        struct wl_buffer *b1 = wl_shm_pool_create_buffer(pool1, 0, w1, h1, stride1,
                                                         WL_SHM_FORMAT_XRGB8888);
        struct wl_buffer *b2 = wl_shm_pool_create_buffer(
            pool1, static_cast<int32_t>(buf1_bytes), w1, h1, stride1, WL_SHM_FORMAT_XRGB8888);
        int rel1 = 0;
        int rel2 = 0;
        wl_buffer_add_listener(b1, &buffer_listener, &rel1);
        wl_buffer_add_listener(b2, &buffer_listener, &rel2);

        /* Attach b1 WITHOUT commit -> must not render or release yet. */
        wl_surface_attach(surf1, b1, 0, 0);
        if (wl_display_roundtrip(dpy) < 0 || rel1 != 0) {
            _exit(55);
        }
        if (!send_token(c2p[1], 'A') || !wait_token(p2c[0], 'a')) {
            _exit(56);
        }

        /* Replace pending b1 with b2, request frame callback, and commit. */
        wl_surface_attach(surf1, b2, 0, 0);
        wl_surface_damage_buffer(surf1, 0, 0, w1, h1);
        struct wl_callback *cb = wl_surface_frame(surf1);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf1);
        if (!wait_frame_cb(dpy, probe, 1) || rel1 != 0 || rel2 != 1) {
            _exit(57);
        }
        /* Destroy both buffers and the pool immediately; committed surface content must persist. */
        wl_buffer_destroy(b1);
        wl_buffer_destroy(b2);
        wl_shm_pool_destroy(pool1);
        munmap(map1, buf1_bytes * 2u);
        close(fd1);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], 'B') || !wait_token(p2c[0], 'b')) {
            _exit(58);
        }

        /* Step C: partial damage_buffer update, then INT32_MAX full surface damage. */
        int fd2 = create_shm_fd(buf1_bytes);
        if (fd2 < 0) {
            _exit(59);
        }
        auto *map2 = static_cast<uint32_t *>(
            mmap(nullptr, buf1_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 0));
        if (map2 == MAP_FAILED) {
            _exit(60);
        }
        fill_u32(map2, static_cast<size_t>(w1) * static_cast<size_t>(h1), 0x002244eeu);
        struct wl_shm_pool *pool2 =
            wl_shm_create_pool(probe.shm, fd2, static_cast<int32_t>(buf1_bytes));
        struct wl_buffer *b3 =
            wl_shm_pool_create_buffer(pool2, 0, w1, h1, stride1, WL_SHM_FORMAT_XRGB8888);
        int rel3 = 0;
        wl_buffer_add_listener(b3, &buffer_listener, &rel3);

        wl_surface_attach(surf1, b3, 0, 0);
        wl_surface_damage_buffer(surf1, 10, 10, 20, 20);
        cb = wl_surface_frame(surf1);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf1);
        if (!wait_frame_cb(dpy, probe, 2) || rel3 != 1) {
            _exit(61);
        }
        if (!send_token(c2p[1], 'C') || !wait_token(p2c[0], 'c')) {
            _exit(62);
        }

        /* Re-attach same buffer with INT32_MAX damage (GTK/Qt pattern) -> updates entire surface. */
        wl_surface_attach(surf1, b3, 0, 0);
        wl_surface_damage(surf1, -50, -50, INT_MAX, INT_MAX);
        cb = wl_surface_frame(surf1);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf1);
        if (!wait_frame_cb(dpy, probe, 3) || rel3 != 2) {
            _exit(63);
        }
        if (!send_token(c2p[1], 'D') || !wait_token(p2c[0], 'd')) {
            _exit(64);
        }

        /* Step E: wl_shm_pool.resize() to a larger buffer + attach(dx=10, dy=6) offset. */
        const int32_t w2 = 160;
        const int32_t h2 = 100;
        const int32_t stride2 = w2 * 4;
        const size_t buf2_bytes = static_cast<size_t>(stride2) * static_cast<size_t>(h2);
        munmap(map2, buf1_bytes);
        if (ftruncate(fd2, static_cast<off_t>(buf2_bytes)) < 0) {
            _exit(65);
        }
        map2 = static_cast<uint32_t *>(
            mmap(nullptr, buf2_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 0));
        if (map2 == MAP_FAILED) {
            _exit(66);
        }
        fill_u32(map2, static_cast<size_t>(w2) * static_cast<size_t>(h2), 0x00108040u);
        wl_shm_pool_resize(pool2, static_cast<int32_t>(buf2_bytes));
        wl_buffer_destroy(b3);
        struct wl_buffer *b4 =
            wl_shm_pool_create_buffer(pool2, 0, w2, h2, stride2, WL_SHM_FORMAT_XRGB8888);
        int rel4 = 0;
        wl_buffer_add_listener(b4, &buffer_listener, &rel4);

        wl_surface_attach(surf1, b4, 10, 6);
        wl_surface_damage_buffer(surf1, 0, 0, w2, h2);
        cb = wl_surface_frame(surf1);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf1);
        if (!wait_frame_cb(dpy, probe, 4) || rel4 != 1) {
            _exit(67);
        }

        /* Step F: second surface with premultiplied ARGB8888 overlapping surf1 and backdrop. */
        struct wl_surface *surf2 = wl_compositor_create_surface(probe.compositor);
        const int32_t aw = 140;
        const int32_t ah = 100;
        const int32_t astride = aw * 4;
        const size_t abytes = static_cast<size_t>(astride) * static_cast<size_t>(ah);
        int fda = create_shm_fd(abytes);
        if (!surf2 || fda < 0) {
            _exit(68);
        }
        auto *mapa = static_cast<uint32_t *>(
            mmap(nullptr, abytes, PROT_READ | PROT_WRITE, MAP_SHARED, fda, 0));
        if (mapa == MAP_FAILED) {
            _exit(69);
        }
        for (int32_t y = 0; y < ah; y++) {
            for (int32_t x = 0; x < aw; x++) {
                uint32_t px = 0x00000000u; /* transparent left half */
                if (x >= 120 && y >= 80) {
                    px = 0xff00cc44u; /* opaque green patch */
                } else if (x >= 70) {
                    px = 0x80800000u; /* 50% premultiplied red */
                }
                mapa[static_cast<size_t>(y) * static_cast<size_t>(aw) + static_cast<size_t>(x)] = px;
            }
        }
        struct wl_shm_pool *poola =
            wl_shm_create_pool(probe.shm, fda, static_cast<int32_t>(abytes));
        struct wl_buffer *ba =
            wl_shm_pool_create_buffer(poola, 0, aw, ah, astride, WL_SHM_FORMAT_ARGB8888);
        int rela = 0;
        wl_buffer_add_listener(ba, &buffer_listener, &rela);
        wl_surface_attach(surf2, ba, 0, 0);
        wl_surface_damage_buffer(surf2, 0, 0, aw, ah);
        cb = wl_surface_frame(surf2);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf2);
        if (!wait_frame_cb(dpy, probe, 5) || rela != 1) {
            _exit(70);
        }
        if (!send_token(c2p[1], 'E') || !wait_token(p2c[0], 'e')) {
            _exit(71);
        }

        /* Step G: unmap surf2 via attach(NULL), and destroy pending buffer on surf1 before commit. */
        wl_surface_attach(surf2, nullptr, 0, 0);
        wl_surface_commit(surf2);

        wl_surface_attach(surf1, b4, 0, 0);
        wl_buffer_destroy(b4); /* destroyed while pending: commit must not crash and must unmap */
        wl_surface_commit(surf1);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], 'F') || !wait_token(p2c[0], 'f')) {
            _exit(72);
        }

        /* Step H: re-commit surf2 and exit abruptly to verify disconnect cleanup restores screen. */
        wl_surface_attach(surf2, ba, 0, 0);
        wl_surface_damage_buffer(surf2, 0, 0, aw, ah);
        cb = wl_surface_frame(surf2);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf2);
        if (!wait_frame_cb(dpy, probe, 6)) {
            _exit(73);
        }
        if (!send_token(c2p[1], 'G') || !wait_token(p2c[0], 'g')) {
            _exit(74);
        }

        munmap(mapa, abytes);
        close(fda);
        munmap(map2, buf2_bytes);
        close(fd2);
        _exit(0);
    }

    close(c2p[1]);
    close(p2c[0]);

    const uint32_t backdrop = gfx::Color::rgb(18, 28, 46).to_argb();

    /* Check A: attach without commit has not mapped or painted anything. */
    assert(pump_until_token(compositor, c2p[0]) == 'A');
    assert(compositor.stats().mapped_surfaces == 0);
    assert(pixel_at(headless, 64, 64) == backdrop);
    assert(send_token(p2c[1], 'a'));

    /* Check B: committed b2 (0x33aa5522 -> opaque 0xffaa5522) persists after pool/buffer destroy. */
    assert(pump_until_token(compositor, c2p[0]) == 'B');
    assert(compositor.stats().mapped_surfaces == 1);
    assert(compositor.stats().committed_buffers == 1);
    assert(pixel_at(headless, 10, 10) == backdrop);
    assert(pixel_at(headless, 64, 64) == 0xffaa5522u);
    assert(pixel_at(headless, 183, 143) == 0xffaa5522u);
    assert(pixel_at(headless, 184, 144) == backdrop);
    /* Force a full redraw via cursor move to confirm compositor-owned texture stays intact. */
    struct gfx_input_event mv{};
    mv.type = GFX_INPUT_POINTER_ABS;
    mv.x = 500;
    mv.y = 400;
    compositor.feed_input_event(mv);
    assert(compositor.step(0) == 0);
    assert(pixel_at(headless, 64, 64) == 0xffaa5522u);
    assert(send_token(p2c[1], 'b'));

    /* Check C: partial damage updated only [10..30) x [10..30) in surface coords. */
    assert(pump_until_token(compositor, c2p[0]) == 'C');
    assert(pixel_at(headless, 64 + 15, 64 + 15) == 0xff2244eeu);
    assert(pixel_at(headless, 64 + 2, 64 + 2) == 0xffaa5522u);
    assert(send_token(p2c[1], 'c'));

    /* Check D: INT32_MAX damage updated the full surface cleanly. */
    assert(pump_until_token(compositor, c2p[0]) == 'D');
    assert(pixel_at(headless, 64 + 2, 64 + 2) == 0xff2244eeu);
    assert(send_token(p2c[1], 'd'));

    /* Check E: resized surf1 at (74, 70) 160x100 + premultiplied ARGB8888 surf2 at (112, 100) 140x100. */
    assert(pump_until_token(compositor, c2p[0]) == 'E');
    assert(compositor.stats().mapped_surfaces == 2);
    assert(pixel_at(headless, 65, 65) == backdrop);
    assert(pixel_at(headless, 74, 70) == 0xff108040u);
    /* Transparent half of surf2 over surf1 shows surf1 untouched. */
    assert(pixel_at(headless, 120, 110) == 0xff108040u);
    /* 50% premultiplied red (0x80800000) over surf1 (16, 128, 64) -> (136, 64, 32). */
    assert(pixel_at(headless, 190, 110) == gfx::Color::rgb(136, 64, 32).to_argb());
    /* 50% premultiplied red (0x80800000) over backdrop (18, 28, 46) -> (137, 14, 23). */
    assert(pixel_at(headless, 240, 110) == gfx::Color::rgb(137, 14, 23).to_argb());
    /* Opaque green patch in surf2 bottom-right. */
    assert(pixel_at(headless, 240, 190) == 0xff00cc44u);
    assert(send_token(p2c[1], 'e'));

    /* Check F: unmap via NULL attach + destroyed pending buffer cleanly clear screen. */
    assert(pump_until_token(compositor, c2p[0]) == 'F');
    assert(compositor.stats().mapped_surfaces == 0);
    assert(pixel_at(headless, 120, 110) == backdrop);
    assert(pixel_at(headless, 240, 190) == backdrop);
    assert(send_token(p2c[1], 'f'));

    /* Check G: surf2 visible again, then client exits abruptly -> screen restored to backdrop. */
    assert(pump_until_token(compositor, c2p[0]) == 'G');
    assert(compositor.stats().mapped_surfaces == 1);
    assert(pixel_at(headless, 240, 190) == 0xff00cc44u);
    assert(send_token(p2c[1], 'g'));

    close(c2p[0]);
    close(p2c[1]);
    assert(pump_until_exit(compositor, child) == 0);
    assert(compositor.stats().active_clients == 0);
    assert(compositor.stats().mapped_surfaces == 0);
    assert(pixel_at(headless, 240, 190) == backdrop);

    compositor.destroy();
    rmdir(tmp_dir);
}

void test_shm_errors_and_sigbus_resilience() {
    char tmp_dir[] = "/tmp/brisa-comp-err-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(320, 240, 60, "ERR-1"));

    comp::CompositorConfig cfg{};
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);

    /* 1. Invalid stride (< width * 4 for XRGB8888): client disconnected with EPROTO. */
    pid_t bad_stride = fork();
    assert(bad_stride >= 0);
    if (bad_stride == 0) {
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(80);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        if (!probe.compositor || !probe.shm) {
            _exit(81);
        }
        int fd = create_shm_fd(4096);
        struct wl_shm_pool *pool = wl_shm_create_pool(probe.shm, fd, 4096);
        /* Passes libwayland's stride >= width check, must be rejected by compositor (< width*4). */
        struct wl_buffer *buf =
            wl_shm_pool_create_buffer(pool, 0, 32, 32, 32, WL_SHM_FORMAT_XRGB8888);
        struct wl_surface *surf = wl_compositor_create_surface(probe.compositor);
        wl_surface_attach(surf, buf, 0, 0);
        wl_surface_commit(surf);
        int rc = wl_display_roundtrip(dpy);
        int err = wl_display_get_error(dpy);
        close(fd);
        wl_display_disconnect(dpy);
        _exit((rc < 0 && err == EPROTO) ? 0 : 82);
    }
    assert(pump_until_exit(compositor, bad_stride) == 0);
    assert(compositor.stats().active_clients == 0);
    assert(compositor.stats().mapped_surfaces == 0);

    /* 2. Invalid buffer scale (<= 0): client disconnected with EPROTO. */
    pid_t bad_scale = fork();
    assert(bad_scale >= 0);
    if (bad_scale == 0) {
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(83);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        struct wl_surface *surf = wl_compositor_create_surface(probe.compositor);
        wl_surface_set_buffer_scale(surf, 0);
        int rc = wl_display_roundtrip(dpy);
        int err = wl_display_get_error(dpy);
        wl_display_disconnect(dpy);
        _exit((rc < 0 && err == EPROTO) ? 0 : 84);
    }
    assert(pump_until_exit(compositor, bad_scale) == 0);
    assert(compositor.stats().active_clients == 0);

    /* 3. Truncated SHM fd causing SIGBUS during compositor upload: compositor survives! */
    pid_t trunc_client = fork();
    assert(trunc_client >= 0);
    if (trunc_client == 0) {
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(85);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        int fd = create_shm_fd(4096);
        struct wl_shm_pool *pool = wl_shm_create_pool(probe.shm, fd, 4096);
        struct wl_buffer *buf =
            wl_shm_pool_create_buffer(pool, 0, 32, 32, 128, WL_SHM_FORMAT_XRGB8888);
        /* Truncate file to 0 bytes so compositor's mmap read raises SIGBUS. */
        if (ftruncate(fd, 0) < 0) {
            _exit(86);
        }
        struct wl_surface *surf = wl_compositor_create_surface(probe.compositor);
        wl_surface_attach(surf, buf, 0, 0);
        wl_surface_commit(surf);
        int rc = wl_display_roundtrip(dpy);
        int err = wl_display_get_error(dpy);
        close(fd);
        wl_display_disconnect(dpy);
        _exit((rc < 0 && err == EPROTO) ? 0 : 87);
    }
    assert(pump_until_exit(compositor, trunc_client) == 0);
    assert(compositor.stats().active_clients == 0);
    assert(compositor.stats().mapped_surfaces == 0);

    /* 4. Healthy client still renders cleanly after all protocol errors and SIGBUS recovery. */
    int c2p[2] = {-1, -1};
    int p2c[2] = {-1, -1};
    assert(pipe(c2p) == 0 && pipe(p2c) == 0);
    pid_t ok_client = fork();
    assert(ok_client >= 0);
    if (ok_client == 0) {
        close(c2p[0]);
        close(p2c[1]);
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(88);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        int fd = create_shm_fd(64u * 64u * 4u);
        auto *map = static_cast<uint32_t *>(
            mmap(nullptr, 64u * 64u * 4u, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        fill_u32(map, 64u * 64u, 0x0000cc88u);
        struct wl_shm_pool *pool = wl_shm_create_pool(probe.shm, fd, 64 * 64 * 4);
        struct wl_buffer *buf =
            wl_shm_pool_create_buffer(pool, 0, 64, 64, 64 * 4, WL_SHM_FORMAT_XRGB8888);
        struct wl_surface *surf = wl_compositor_create_surface(probe.compositor);
        wl_surface_attach(surf, buf, 0, 0);
        struct wl_callback *cb = wl_surface_frame(surf);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surf);
        if (!wait_frame_cb(dpy, probe, 1)) {
            _exit(89);
        }
        if (!send_token(c2p[1], 'K') || !wait_token(p2c[0], 'k')) {
            _exit(90);
        }
        munmap(map, 64u * 64u * 4u);
        close(fd);
        wl_buffer_destroy(buf);
        wl_shm_pool_destroy(pool);
        wl_surface_destroy(surf);
        wl_shm_destroy(probe.shm);
        wl_output_release(probe.output);
        wl_compositor_destroy(probe.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }
    close(c2p[1]);
    close(p2c[0]);
    assert(pump_until_token(compositor, c2p[0]) == 'K');
    assert(pixel_at(headless, 64, 64) == 0xff00cc88u);
    assert(send_token(p2c[1], 'k'));
    close(c2p[0]);
    close(p2c[1]);
    assert(pump_until_exit(compositor, ok_client) == 0);

    compositor.destroy();
    rmdir(tmp_dir);
}

void test_custom_socket_name() {
    char tmp_dir[] = "/tmp/brisa-comp-sock-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(320, 240, 60, "MINI-1"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "brisa-test-7";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(strcmp(compositor.socket_name(), "brisa-test-7") == 0);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        struct wl_display *dpy = wl_display_connect("brisa-test-7");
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

void test_region_algebra() {
    comp::Region r;
    assert(r.empty() && r.area() == 0);

    /* Overlapping adds stay pairwise disjoint with exact union area. */
    r.add(gfx::Rect{10, 10, 40, 40});
    r.add(gfx::Rect{30, 30, 40, 40});
    assert(r.area() == 40u * 40u + 40u * 40u - 20u * 20u);
    for (size_t i = 0; i < r.count(); i++) {
        for (size_t j = i + 1; j < r.count(); j++) {
            assert(r.rects()[i].intersect(r.rects()[j]).empty());
        }
    }
    assert(r.contains(15, 15));
    assert(r.contains(40, 40));
    assert(r.contains(65, 65));
    assert(!r.contains(15, 65));

    /* Subtracting a center hole splits into 4 disjoint strips with exact area. */
    comp::Region box(gfx::Rect{0, 0, 100, 100});
    box.subtract(gfx::Rect{20, 30, 40, 30}, false);
    assert(box.count() == 4);
    assert(box.area() == 100u * 100u - 40u * 30u);
    assert(!box.contains(35, 45));
    assert(box.contains(10, 45));
    assert(box.contains(70, 45));
    assert(box.contains(35, 10));
    assert(box.contains(35, 70));

    /* Edge coalescing merges adjacent matching strips. */
    comp::Region adj(gfx::Rect{0, 0, 50, 20});
    adj.add(gfx::Rect{50, 0, 30, 20});
    assert(adj.count() == 1);
    assert(adj.extents().x == 0 && adj.extents().w == 80 && adj.extents().h == 20);

    /* INT32_MAX coordinates clamp safely without integer overflow. */
    comp::Region huge;
    huge.add_box(-50, -50, static_cast<int64_t>(INT_MAX), static_cast<int64_t>(INT_MAX));
    huge.intersect_rect(gfx::Rect{0, 0, 640, 480});
    assert(huge.area() == 640u * 480u);

    /* Overflow fallback: conservative keeps coverage, non-conservative never invents coverage. */
    comp::Region many;
    for (int i = 0; i < 80; i++) {
        many.add(gfx::Rect{i * 4, (i % 5) * 4, 2, 2});
    }
    assert(many.count() <= comp::Region::MAX_RECTS);
    assert(many.contains(0, 0));
    assert(many.contains(79 * 4, (79 % 5) * 4));
}

void test_composition_stacking_alpha_damage_and_idle() {
    char tmp_dir[] = "/tmp/brisa-comp-dmg-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "DMG-1"));

    comp::CompositorConfig cfg{};
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));

    /* Initial frame paints full screen once; subsequent idle steps render 0 frames. */
    assert(compositor.step(0) == 0);
    assert(headless.flip_count() == 1);
    assert(compositor.stats().last_frame_damaged_pixels == 640u * 480u);
    for (int i = 0; i < 5; i++) {
        assert(compositor.step(2) == 0);
    }
    assert(headless.flip_count() == 1);

    /* Move cursor away from window area (to 560, 400) so cursor and window damage stay separate. */
    struct gfx_input_event mv{};
    mv.type = GFX_INPUT_POINTER_ABS;
    mv.x = 560;
    mv.y = 400;
    compositor.feed_input_event(mv);
    assert(compositor.step(0) == 0);
    assert(headless.flip_count() == 2); /* Both double-buffered swapchain buffers initialized. */
    uint32_t cursor_shadow_ref = pixel_at(headless, 560, 415);
    uint32_t cursor_body_ref = pixel_at(headless, 563, 407);
    assert(cursor_body_ref == gfx::Color::rgb(255, 255, 255).to_argb());

    int c2p[2] = {-1, -1};
    int p2c[2] = {-1, -1};
    assert(pipe(c2p) == 0 && pipe(p2c) == 0);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(c2p[0]);
        close(p2c[1]);

        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) {
            _exit(90);
        }
        ClientProbeState probe{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &registry_listener, &probe);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (!probe.compositor || !probe.shm) {
            _exit(91);
        }

        /* surfA: 200x160 opaque XRGB8888 (0x204080) placed at default slot 0 -> (64, 64). */
        const int32_t wa = 200, ha = 160;
        const size_t bytes_a = static_cast<size_t>(wa) * static_cast<size_t>(ha) * 4u;
        int fda = create_shm_fd(bytes_a);
        auto *mapa = static_cast<uint32_t *>(
            mmap(nullptr, bytes_a, PROT_READ | PROT_WRITE, MAP_SHARED, fda, 0));
        fill_u32(mapa, static_cast<size_t>(wa) * static_cast<size_t>(ha), 0x00204080u);
        struct wl_shm_pool *poola = wl_shm_create_pool(probe.shm, fda, static_cast<int32_t>(bytes_a));
        struct wl_buffer *bufa =
            wl_shm_pool_create_buffer(poola, 0, wa, ha, wa * 4, WL_SHM_FORMAT_XRGB8888);
        struct wl_surface *surfa = wl_compositor_create_surface(probe.compositor);
        wl_surface_attach(surfa, bufa, 0, 0);
        wl_surface_damage_buffer(surfa, 0, 0, wa, ha);
        wl_surface_commit(surfa);

        /* surfB: 200x160 ARGB8888 at slot 1 -> (112, 100); left half opaque blue (with
         * set_opaque_region), right half 50% premultiplied red.
         */
        const int32_t wb = 200, hb = 160;
        const size_t bytes_b = static_cast<size_t>(wb) * static_cast<size_t>(hb) * 4u;
        int fdb = create_shm_fd(bytes_b);
        auto *mapb = static_cast<uint32_t *>(
            mmap(nullptr, bytes_b, PROT_READ | PROT_WRITE, MAP_SHARED, fdb, 0));
        for (int32_t y = 0; y < hb; y++) {
            for (int32_t x = 0; x < wb; x++) {
                mapb[static_cast<size_t>(y) * static_cast<size_t>(wb) + static_cast<size_t>(x)] =
                    (x < 100) ? 0xff1050c0u : 0x80800000u;
            }
        }
        struct wl_shm_pool *poolb = wl_shm_create_pool(probe.shm, fdb, static_cast<int32_t>(bytes_b));
        struct wl_buffer *bufb =
            wl_shm_pool_create_buffer(poolb, 0, wb, hb, wb * 4, WL_SHM_FORMAT_ARGB8888);
        struct wl_surface *surfb = wl_compositor_create_surface(probe.compositor);
        struct wl_region *opb = wl_compositor_create_region(probe.compositor);
        wl_region_add(opb, 0, 0, 100, hb);
        wl_surface_set_opaque_region(surfb, opb);
        wl_region_destroy(opb); /* Must persist in surface state after wl_region destruction. */
        wl_surface_attach(surfb, bufb, 0, 0);
        wl_surface_damage_buffer(surfb, 0, 0, wb, hb);
        wl_surface_commit(surfb);

        /* surfC: 120x100 opaque XRGB8888 (0x30a040) at slot 2 -> (160, 136). */
        const int32_t wc = 120, hc = 100;
        const size_t bytes_c = static_cast<size_t>(wc) * static_cast<size_t>(hc) * 4u;
        int fdc = create_shm_fd(bytes_c);
        auto *mapc = static_cast<uint32_t *>(
            mmap(nullptr, bytes_c, PROT_READ | PROT_WRITE, MAP_SHARED, fdc, 0));
        fill_u32(mapc, static_cast<size_t>(wc) * static_cast<size_t>(hc), 0x0030a040u);
        struct wl_shm_pool *poolc = wl_shm_create_pool(probe.shm, fdc, static_cast<int32_t>(bytes_c));
        struct wl_buffer *bufc =
            wl_shm_pool_create_buffer(poolc, 0, wc, hc, wc * 4, WL_SHM_FORMAT_XRGB8888);
        struct wl_surface *surfc = wl_compositor_create_surface(probe.compositor);
        wl_surface_attach(surfc, bufc, 0, 0);
        wl_surface_damage_buffer(surfc, 0, 0, wc, hc);
        struct wl_callback *cb = wl_surface_frame(surfc);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surfc);
        if (!wait_frame_cb(dpy, probe, 1)) {
            _exit(92);
        }
        if (!send_token(c2p[1], '1') || !wait_token(p2c[0], '1')) {
            _exit(93);
        }

        /* Two consecutive 20x20 partial updates inside opaque surfC (so prev_damage is also 20x20). */
        for (int32_t y = 10; y < 30; y++) {
            for (int32_t x = 10; x < 30; x++) {
                mapc[static_cast<size_t>(y) * static_cast<size_t>(wc) + static_cast<size_t>(x)] =
                    0x00e0c010u;
            }
        }
        wl_surface_attach(surfc, bufc, 0, 0);
        wl_surface_damage_buffer(surfc, 10, 10, 20, 20);
        cb = wl_surface_frame(surfc);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surfc);
        if (!wait_frame_cb(dpy, probe, 2)) {
            _exit(94);
        }

        for (int32_t y = 40; y < 60; y++) {
            for (int32_t x = 40; x < 60; x++) {
                mapc[static_cast<size_t>(y) * static_cast<size_t>(wc) + static_cast<size_t>(x)] =
                    0x009020d0u;
            }
        }
        wl_surface_attach(surfc, bufc, 0, 0);
        wl_surface_damage_buffer(surfc, 40, 40, 20, 20);
        cb = wl_surface_frame(surfc);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surfc);
        if (!wait_frame_cb(dpy, probe, 3)) {
            _exit(95);
        }
        if (!send_token(c2p[1], '2') || !wait_token(p2c[0], '2')) {
            _exit(96);
        }

        /* Two consecutive 16x16 updates inside surfB's declared opaque region (x=[8..24), y=[8..24)),
         * overlapping surfA but uncovered by surfC -> surfA and backdrop must be culled.
         */
        for (int32_t y = 8; y < 24; y++) {
            for (int32_t x = 8; x < 24; x++) {
                mapb[static_cast<size_t>(y) * static_cast<size_t>(wb) + static_cast<size_t>(x)] =
                    0xff22aaccU;
            }
        }
        wl_surface_attach(surfb, bufb, 0, 0);
        wl_surface_damage_buffer(surfb, 8, 8, 16, 16);
        cb = wl_surface_frame(surfb);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surfb);
        if (!wait_frame_cb(dpy, probe, 4)) {
            _exit(97);
        }
        for (int32_t y = 8; y < 24; y++) {
            for (int32_t x = 24; x < 40; x++) {
                mapb[static_cast<size_t>(y) * static_cast<size_t>(wb) + static_cast<size_t>(x)] =
                    0xff44cc88u;
            }
        }
        wl_surface_attach(surfb, bufb, 0, 0);
        wl_surface_damage_buffer(surfb, 24, 8, 16, 16);
        cb = wl_surface_frame(surfb);
        wl_callback_add_listener(cb, &frame_listener, &probe);
        wl_surface_commit(surfb);
        if (!wait_frame_cb(dpy, probe, 5)) {
            _exit(98);
        }
        if (!send_token(c2p[1], '3') || !wait_token(p2c[0], '3')) {
            _exit(99);
        }

        /* Wait while parent tests stacking order (raise/lower), move, and cursor partial damage. */
        if (!send_token(c2p[1], '4') || !wait_token(p2c[0], '4')) {
            _exit(100);
        }

        munmap(mapc, bytes_c);
        close(fdc);
        munmap(mapb, bytes_b);
        close(fdb);
        munmap(mapa, bytes_a);
        close(fda);
        wl_buffer_destroy(bufc);
        wl_shm_pool_destroy(poolc);
        wl_surface_destroy(surfc);
        wl_buffer_destroy(bufb);
        wl_shm_pool_destroy(poolb);
        wl_surface_destroy(surfb);
        wl_buffer_destroy(bufa);
        wl_shm_pool_destroy(poola);
        wl_surface_destroy(surfa);
        wl_shm_destroy(probe.shm);
        wl_compositor_destroy(probe.compositor);
        wl_registry_destroy(reg);
        wl_display_roundtrip(dpy);
        wl_display_disconnect(dpy);
        _exit(0);
    }

    close(c2p[1]);
    close(p2c[0]);

    const uint32_t backdrop = gfx::Color::rgb(18, 28, 46).to_argb();

    /* Step 1: 3 overlapping surfaces rendered bottom-to-top (surfA < surfB < surfC). */
    assert(pump_until_token(compositor, c2p[0]) == '1');
    assert(compositor.mapped_surface_count() == 3);
    uint32_t id_a = compositor.mapped_surface_id_at(0);
    uint32_t id_b = compositor.mapped_surface_id_at(1);
    uint32_t id_c = compositor.mapped_surface_id_at(2);
    assert(id_a != 0 && id_b != 0 && id_c != 0);
    assert(pixel_at(headless, 70, 70) == 0xff204080u); /* surfA exposed */
    assert(pixel_at(headless, 120, 110) == 0xff1050c0u); /* surfB opaque left over surfA */
    /* surfB 50% red (0x80800000) over surfA (32,64,128) at (220,110) -> (144,32,64). */
    assert(pixel_at(headless, 220, 110) == gfx::Color::rgb(144, 32, 64).to_argb());
    /* surfB 50% red over backdrop (18,28,46) at (290,110) -> (137,14,23). */
    assert(pixel_at(headless, 290, 110) == gfx::Color::rgb(137, 14, 23).to_argb());
    assert(pixel_at(headless, 180, 160) == 0xff30a040u); /* surfC on top of both */
    assert(send_token(p2c[1], '1'));

    /* Step 2: consecutive 20x20 partial damage inside opaque surfC -> 800 px repainted, 0 backdrop,
     * 1 surface drawn (surfA and surfB culled), and untouched cursor shadow not double-blended.
     */
    assert(pump_until_token(compositor, c2p[0]) == '2');
    comp::CompositorStats st = compositor.stats();
    assert(st.last_frame_damaged_pixels == 800u);
    assert(st.last_frame_backdrop_pixels == 0u);
    assert(st.last_frame_drawn_surfaces == 1u);
    assert(headless.last_filled_pixels() == 0u);
    assert(headless.last_blitted_pixels() == 800u);
    assert(pixel_at(headless, 160 + 15, 136 + 15) == 0xffe0c010u);
    assert(pixel_at(headless, 160 + 45, 136 + 45) == 0xff9020d0u);
    assert(pixel_at(headless, 160 + 5, 136 + 5) == 0xff30a040u);
    /* Cursor shadow pixel must match reference identically (no double-blending on partial frames). */
    assert(pixel_at(headless, 560, 415) == cursor_shadow_ref);
    assert(pixel_at(headless, 563, 407) == cursor_body_ref);
    assert(send_token(p2c[1], '2'));

    /* Step 3: consecutive 16x16 updates inside surfB's ARGB8888 opaque_region -> 512 px repainted,
     * 0 backdrop, 1 surface drawn (surfA underneath culled).
     */
    assert(pump_until_token(compositor, c2p[0]) == '3');
    st = compositor.stats();
    assert(st.last_frame_damaged_pixels == 512u);
    assert(st.last_frame_backdrop_pixels == 0u);
    assert(st.last_frame_drawn_surfaces == 1u);
    assert(headless.last_filled_pixels() == 0u);
    assert(pixel_at(headless, 112 + 12, 100 + 12) == 0xff22aaccu);
    assert(pixel_at(headless, 112 + 30, 100 + 12) == 0xff44cc88u);
    assert(send_token(p2c[1], '3'));

    /* Step 4: test stacking raise/lower, move, coalesced software cursor damage, and idle 0 frames. */
    assert(pump_until_token(compositor, c2p[0]) == '4');

    /* Raise surfA above surfB and surfC: overlap at (180,160) now shows surfA, damaged < full. */
    assert(compositor.raise_surface_by_id(id_a));
    assert(compositor.step(0) == 0);
    assert(compositor.mapped_surface_id_at(2) == id_a);
    assert(pixel_at(headless, 180, 160) == 0xff204080u);
    assert(pixel_at(headless, 120, 110) == 0xff204080u);
    assert(compositor.stats().last_frame_damaged_pixels < 640u * 480u);

    /* Lower surfA back to bottom: surfC is visible at (180,160) and surfB at (120,110) again. */
    assert(compositor.lower_surface_by_id(id_a));
    assert(compositor.step(0) == 0);
    assert(compositor.mapped_surface_id_at(0) == id_a);
    assert(pixel_at(headless, 180, 160) == 0xffe0c010u);
    assert(pixel_at(headless, 165, 141) == 0xff30a040u);
    assert(pixel_at(headless, 112 + 30, 100 + 12) == 0xff44cc88u);

    /* Move surfC away to (380, 260): old area reveals surfB, new area displays surfC. */
    assert(compositor.move_surface_by_id(id_c, 380, 260));
    assert(compositor.step(0) == 0);
    assert(pixel_at(headless, 180, 160) == 0xff1050c0u);
    assert(pixel_at(headless, 380 + 45, 260 + 45) == 0xff9020d0u);

    /* Coalesced cursor movement: 3 moves before step(0), then 1 more tiny move -> tiny damage. */
    for (int k = 1; k <= 3; k++) {
        mv.type = GFX_INPUT_POINTER_ABS;
        mv.x = 500 - k * 10;
        mv.y = 350;
        compositor.feed_input_event(mv);
    }
    assert(compositor.step(0) == 0);
    mv.type = GFX_INPUT_POINTER_ABS;
    mv.x = 420;
    mv.y = 350;
    compositor.feed_input_event(mv);
    assert(compositor.step(0) == 0);
    assert(compositor.stats().last_frame_damaged_pixels <= 24u * 24u * 4u);
    assert(pixel_at(headless, 563, 407) == backdrop);
    assert(pixel_at(headless, 423, 357) == gfx::Color::rgb(255, 255, 255).to_argb());

    /* Idle check with 3 mapped surfaces: 0 frames rendered across repeated event-loop waits. */
    uint64_t flips_idle = headless.flip_count();
    for (int i = 0; i < 5; i++) {
        assert(compositor.step(2) == 0);
    }
    assert(headless.flip_count() == flips_idle);

    assert(send_token(p2c[1], '4'));
    close(c2p[0]);
    close(p2c[1]);
    assert(pump_until_exit(compositor, child) == 0);
    assert(compositor.stats().mapped_surfaces == 0);
    assert(pixel_at(headless, 70, 70) == backdrop);
    assert(pixel_at(headless, 380 + 45, 260 + 45) == backdrop);

    compositor.destroy();
    rmdir(tmp_dir);
}

void test_xkb_keymap_generation() {
    struct gfx_keymap km;
    gfx_keymap_init(&km);
    assert(gfx_keymap_load_file(&km, "share/keymaps/es.map") == 0);

    char buf[32768];
    size_t len = comp::generate_xkb_keymap(&km, buf, sizeof(buf));
    assert(len > 500 && len < sizeof(buf));
    assert(strstr(buf, "xkb_keymap {") != nullptr);
    assert(strstr(buf, "xkb_keycodes") != nullptr);
    assert(strstr(buf, "xkb_types") != nullptr);
    assert(strstr(buf, "xkb_compatibility") != nullptr);
    assert(strstr(buf, "xkb_symbols \"brisa_es\"") != nullptr);
    assert(strstr(buf, "U00F1") != nullptr);      /* ñ in es.map */
    assert(strstr(buf, "U20AC") != nullptr);      /* € in es.map */
    assert(strstr(buf, "dead_acute") != nullptr); /* dead_acute in es.map */
    assert(strstr(buf, "modifier_map Shift") != nullptr);

    uint32_t fd_size = 0;
    int fd = comp::create_xkb_keymap_fd(&km, &fd_size);
    assert(fd >= 0 && fd_size == len + 1);
    auto *mapped = static_cast<char *>(mmap(nullptr, fd_size, PROT_READ, MAP_PRIVATE, fd, 0));
    assert(mapped != MAP_FAILED);
    assert(mapped[fd_size - 1] == '\0');
    assert(memcmp(mapped, buf, len) == 0);
    munmap(mapped, fd_size);
    close(fd);
}

struct InputClientState {
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    uint32_t seat_caps;
    char seat_name[32];

    uint32_t keymap_format;
    uint32_t keymap_size;
    bool keymap_valid_xkb;
    int32_t repeat_rate;
    int32_t repeat_delay;
    int repeat_info_count;

    int ptr_enter_count;
    int ptr_leave_count;
    int ptr_motion_count;
    int ptr_button_count;
    int ptr_axis_count;
    int ptr_frame_count;
    uint32_t last_ptr_enter_serial;
    int32_t last_ptr_x;
    int32_t last_ptr_y;
    uint32_t last_button;
    uint32_t last_button_state;
    int32_t last_axis_discrete;
    int32_t last_axis_val;

    int kbd_enter_count;
    int kbd_leave_count;
    int kbd_key_count;
    int kbd_mods_count;
    uint32_t last_key;
    uint32_t last_key_state;
    uint32_t last_mods_depressed;
    uint32_t last_mods_locked;
};

void inp_ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s,
                   wl_fixed_t sx, wl_fixed_t sy) {
    (void)p;
    (void)s;
    auto *st = static_cast<InputClientState *>(data);
    st->ptr_enter_count++;
    st->last_ptr_enter_serial = serial;
    st->last_ptr_x = wl_fixed_to_int(sx);
    st->last_ptr_y = wl_fixed_to_int(sy);
}
void inp_ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    (void)p;
    (void)serial;
    (void)s;
    static_cast<InputClientState *>(data)->ptr_leave_count++;
}
void inp_ptr_motion(void *data, struct wl_pointer *p, uint32_t t, wl_fixed_t sx, wl_fixed_t sy) {
    (void)p;
    (void)t;
    auto *st = static_cast<InputClientState *>(data);
    st->ptr_motion_count++;
    st->last_ptr_x = wl_fixed_to_int(sx);
    st->last_ptr_y = wl_fixed_to_int(sy);
}
void inp_ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t btn,
                    uint32_t state) {
    (void)p;
    (void)serial;
    (void)t;
    auto *st = static_cast<InputClientState *>(data);
    st->ptr_button_count++;
    st->last_button = btn;
    st->last_button_state = state;
}
void inp_ptr_axis(void *data, struct wl_pointer *p, uint32_t t, uint32_t axis, wl_fixed_t val) {
    (void)p;
    (void)t;
    (void)axis;
    auto *st = static_cast<InputClientState *>(data);
    st->ptr_axis_count++;
    st->last_axis_val = wl_fixed_to_int(val);
}
void inp_ptr_frame(void *data, struct wl_pointer *p) {
    (void)p;
    static_cast<InputClientState *>(data)->ptr_frame_count++;
}
void inp_ptr_axis_source(void *data, struct wl_pointer *p, uint32_t src) {
    (void)data;
    (void)p;
    (void)src;
}
void inp_ptr_axis_stop(void *data, struct wl_pointer *p, uint32_t t, uint32_t axis) {
    (void)data;
    (void)p;
    (void)t;
    (void)axis;
}
void inp_ptr_axis_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t discrete) {
    (void)p;
    (void)axis;
    static_cast<InputClientState *>(data)->last_axis_discrete = discrete;
}

const struct wl_pointer_listener *get_inp_ptr_listener() {
    static struct wl_pointer_listener l;
    static bool ready = false;
    if (!ready) {
        memset(&l, 0, sizeof(l));
        l.enter = inp_ptr_enter;
        l.leave = inp_ptr_leave;
        l.motion = inp_ptr_motion;
        l.button = inp_ptr_button;
        l.axis = inp_ptr_axis;
        l.frame = inp_ptr_frame;
        l.axis_source = inp_ptr_axis_source;
        l.axis_stop = inp_ptr_axis_stop;
        l.axis_discrete = inp_ptr_axis_discrete;
        ready = true;
    }
    return &l;
}

void inp_kbd_keymap(void *data, struct wl_keyboard *k, uint32_t fmt, int32_t fd, uint32_t size) {
    (void)k;
    auto *st = static_cast<InputClientState *>(data);
    st->keymap_format = fmt;
    st->keymap_size = size;
    if (fd >= 0 && size > 0) {
        auto *m = static_cast<char *>(mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0));
        if (m != MAP_FAILED) {
            st->keymap_valid_xkb =
                (m[size - 1] == '\0' && strstr(m, "xkb_keymap {") != nullptr &&
                 strstr(m, "xkb_symbols") != nullptr);
            munmap(m, size);
        }
        close(fd);
    }
}
void inp_kbd_enter(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s,
                   struct wl_array *keys) {
    (void)k;
    (void)serial;
    (void)s;
    (void)keys;
    static_cast<InputClientState *>(data)->kbd_enter_count++;
}
void inp_kbd_leave(void *data, struct wl_keyboard *k, uint32_t serial, struct wl_surface *s) {
    (void)k;
    (void)serial;
    (void)s;
    static_cast<InputClientState *>(data)->kbd_leave_count++;
}
void inp_kbd_key(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t t, uint32_t key,
                 uint32_t state) {
    (void)k;
    (void)serial;
    (void)t;
    auto *st = static_cast<InputClientState *>(data);
    st->kbd_key_count++;
    st->last_key = key;
    st->last_key_state = state;
}
void inp_kbd_mods(void *data, struct wl_keyboard *k, uint32_t serial, uint32_t dep, uint32_t lat,
                  uint32_t lock, uint32_t grp) {
    (void)k;
    (void)serial;
    (void)lat;
    (void)grp;
    auto *st = static_cast<InputClientState *>(data);
    st->kbd_mods_count++;
    st->last_mods_depressed = dep;
    st->last_mods_locked = lock;
}
void inp_kbd_repeat(void *data, struct wl_keyboard *k, int32_t rate, int32_t delay) {
    (void)k;
    auto *st = static_cast<InputClientState *>(data);
    st->repeat_rate = rate;
    st->repeat_delay = delay;
    st->repeat_info_count++;
}

const struct wl_keyboard_listener inp_kbd_listener = {
    inp_kbd_keymap, inp_kbd_enter, inp_kbd_leave, inp_kbd_key, inp_kbd_mods, inp_kbd_repeat,
};

void inp_seat_caps(void *data, struct wl_seat *seat, uint32_t caps) {
    auto *st = static_cast<InputClientState *>(data);
    st->seat_caps = caps;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) != 0 && !st->pointer) {
        st->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(st->pointer, get_inp_ptr_listener(), st);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && !st->keyboard) {
        st->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(st->keyboard, &inp_kbd_listener, st);
    }
}
void inp_seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)seat;
    auto *st = static_cast<InputClientState *>(data);
    snprintf(st->seat_name, sizeof(st->seat_name), "%s", name ? name : "");
}

const struct wl_seat_listener inp_seat_listener = {
    inp_seat_caps,
    inp_seat_name,
};

void inp_reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                    uint32_t version) {
    auto *st = static_cast<InputClientState *>(data);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        st->compositor = static_cast<struct wl_compositor *>(
            wl_registry_bind(reg, name, &wl_compositor_interface, version < 4u ? version : 4u));
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        st->shm = static_cast<struct wl_shm *>(
            wl_registry_bind(reg, name, &wl_shm_interface, version < 1u ? version : 1u));
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        st->seat = static_cast<struct wl_seat *>(
            wl_registry_bind(reg, name, &wl_seat_interface, version < 7u ? version : 7u));
        wl_seat_add_listener(st->seat, &inp_seat_listener, st);
    }
}

const struct wl_registry_listener inp_reg_listener = {
    inp_reg_global,
    on_registry_remove,
};

void test_input_routing_focus_click_and_repeat() {
    char tmp_dir[] = "/tmp/brisa-comp-inp-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "INP-1"));

    comp::CompositorConfig cfg{};
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.repeat_rate = 50; /* fast repeat for deterministic test timing */
    cfg.repeat_delay = 25;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);

    /* Spawn Client A (surfA 200x160 at (64,64) with click-through hole [0..40)x[0..40)). */
    int a_c2p[2] = {-1, -1}, a_p2c[2] = {-1, -1};
    int b_c2p[2] = {-1, -1}, b_p2c[2] = {-1, -1};
    assert(pipe(a_c2p) == 0 && pipe(a_p2c) == 0 && pipe(b_c2p) == 0 && pipe(b_p2c) == 0);

    pid_t pid_a = fork();
    assert(pid_a >= 0);
    if (pid_a == 0) {
        close(a_c2p[0]);
        close(a_p2c[1]);
        close(b_c2p[0]);
        close(b_c2p[1]);
        close(b_p2c[0]);
        close(b_p2c[1]);

        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) _exit(10);
        InputClientState st{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &inp_reg_listener, &st);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (!st.compositor || !st.shm || !st.seat || !st.pointer || !st.keyboard ||
            strcmp(st.seat_name, "seat0") != 0 ||
            st.keymap_format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !st.keymap_valid_xkb ||
            st.repeat_rate != 50 || st.repeat_delay != 25) {
            _exit(11);
        }

        const int32_t w = 200, h = 160;
        const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
        int fd = create_shm_fd(bytes);
        auto *map =
            static_cast<uint32_t *>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        fill_u32(map, static_cast<size_t>(w) * static_cast<size_t>(h), 0x002266aau);
        struct wl_shm_pool *pool = wl_shm_create_pool(st.shm, fd, static_cast<int32_t>(bytes));
        struct wl_buffer *buf =
            wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
        struct wl_surface *surf = wl_compositor_create_surface(st.compositor);

        /* Input region covers whole surface EXCEPT top-left 40x40 corner. */
        struct wl_region *inp_rgn = wl_compositor_create_region(st.compositor);
        wl_region_add(inp_rgn, 0, 0, w, h);
        wl_region_subtract(inp_rgn, 0, 0, 40, 40);
        wl_surface_set_input_region(surf, inp_rgn);
        wl_region_destroy(inp_rgn);

        wl_surface_attach(surf, buf, 0, 0);
        wl_surface_damage_buffer(surf, 0, 0, w, h);
        wl_surface_commit(surf);
        wl_display_roundtrip(dpy);
        if (!send_token(a_c2p[1], '1') || !wait_token(a_p2c[0], '1')) _exit(12);

        /* Wait until pointer enters surfA (after skipping click-through hole). */
        while (st.ptr_enter_count < 1) {
            if (wl_display_dispatch(dpy) < 0) _exit(13);
        }
        if (st.last_ptr_x != 51 || st.last_ptr_y != 11 || st.ptr_frame_count < 1) _exit(14);
        if (!send_token(a_c2p[1], '2') || !wait_token(a_p2c[0], '2')) _exit(15);

        /* Wait for pointer leave (moved onto surfB), then re-enter + click-to-focus + KEY_C. */
        while (st.ptr_leave_count < 1) {
            if (wl_display_dispatch(dpy) < 0) _exit(16);
        }
        if (!send_token(a_c2p[1], '3') || !wait_token(a_p2c[0], '3')) _exit(17);

        /* Expect repeat_info update (30, 250), pointer re-enter, click, kbd enter, and KEY_C. */
        while (st.kbd_key_count < 2 || st.repeat_rate != 30) {
            if (wl_display_dispatch(dpy) < 0) _exit(18);
        }
        if (st.ptr_enter_count < 2 || st.ptr_button_count < 2 || st.last_button != BTN_LEFT ||
            st.last_key != KEY_C || st.last_key_state != WL_KEYBOARD_KEY_STATE_RELEASED ||
            st.repeat_delay != 250) {
            _exit(19);
        }
        if (!send_token(a_c2p[1], '4') || !wait_token(a_p2c[0], '4')) _exit(20);

        /* Implicit drag grab: press on surfA, drag to (400, 400) -> local (336, 336) without leave. */
        int leaves_before_drag = st.ptr_leave_count;
        while (st.last_ptr_x != 336 || st.last_ptr_y != 336) {
            if (wl_display_dispatch(dpy) < 0) _exit(21);
        }
        if (st.ptr_leave_count != leaves_before_drag) _exit(22);
        if (!send_token(a_c2p[1], '5') || !wait_token(a_p2c[0], '5')) _exit(23);

        /* Button released outside surfA -> pointer leave delivered. */
        while (st.ptr_leave_count <= leaves_before_drag) {
            if (wl_display_dispatch(dpy) < 0) _exit(24);
        }
        if (!send_token(a_c2p[1], '6') || !wait_token(a_p2c[0], '6')) _exit(25);

        /* Re-enter surfA and set a custom 16x16 cyan cursor, then hide cursor with NULL. */
        int enters_before = st.ptr_enter_count;
        while (st.ptr_enter_count <= enters_before) {
            if (wl_display_dispatch(dpy) < 0) _exit(26);
        }
        int cfd = create_shm_fd(16u * 16u * 4u);
        auto *cmap = static_cast<uint32_t *>(
            mmap(nullptr, 16u * 16u * 4u, PROT_READ | PROT_WRITE, MAP_SHARED, cfd, 0));
        fill_u32(cmap, 16u * 16u, 0xff00eeffu);
        struct wl_shm_pool *cpool = wl_shm_create_pool(st.shm, cfd, 16 * 16 * 4);
        struct wl_buffer *cbuf =
            wl_shm_pool_create_buffer(cpool, 0, 16, 16, 16 * 4, WL_SHM_FORMAT_ARGB8888);
        struct wl_surface *csurf = wl_compositor_create_surface(st.compositor);
        wl_pointer_set_cursor(st.pointer, st.last_ptr_enter_serial, csurf, 0, 0);
        wl_surface_attach(csurf, cbuf, 0, 0);
        wl_surface_commit(csurf);
        wl_display_roundtrip(dpy);
        if (!send_token(a_c2p[1], '7') || !wait_token(a_p2c[0], '7')) _exit(27);

        wl_pointer_set_cursor(st.pointer, st.last_ptr_enter_serial, nullptr, 0, 0);
        wl_display_roundtrip(dpy);
        if (!send_token(a_c2p[1], '8') || !wait_token(a_p2c[0], '8')) _exit(28);

        /* Disconnect cleanly -> parent verifies keyboard focus falls back to Client B. */
        munmap(cmap, 16u * 16u * 4u);
        close(cfd);
        wl_buffer_destroy(cbuf);
        wl_shm_pool_destroy(cpool);
        wl_surface_destroy(csurf);
        munmap(map, bytes);
        close(fd);
        wl_buffer_destroy(buf);
        wl_shm_pool_destroy(pool);
        wl_surface_destroy(surf);
        wl_keyboard_release(st.keyboard);
        wl_pointer_release(st.pointer);
        wl_seat_release(st.seat);
        wl_shm_destroy(st.shm);
        wl_compositor_destroy(st.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }

    close(a_c2p[1]);
    close(a_p2c[0]);
    assert(pump_until_token(compositor, a_c2p[0]) == '1');
    uint32_t id_a = compositor.mapped_surface_id_at(0);
    assert(id_a != 0);
    assert(compositor.keyboard_focus_surface_id() == id_a);

    /* Spawn Client B (surfB 200x160 at slot 1 -> (112,100), auto-focused on map). */
    pid_t pid_b = fork();
    assert(pid_b >= 0);
    if (pid_b == 0) {
        close(b_c2p[0]);
        close(b_p2c[1]);
        close(a_c2p[0]);
        close(a_p2c[1]);

        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) _exit(30);
        InputClientState st{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &inp_reg_listener, &st);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (!st.compositor || !st.shm || !st.seat || !st.pointer || !st.keyboard) _exit(31);

        const int32_t w = 200, h = 160;
        const size_t bytes = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
        int fd = create_shm_fd(bytes);
        auto *map =
            static_cast<uint32_t *>(mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
        fill_u32(map, static_cast<size_t>(w) * static_cast<size_t>(h), 0x0044aa44u);
        struct wl_shm_pool *pool = wl_shm_create_pool(st.shm, fd, static_cast<int32_t>(bytes));
        struct wl_buffer *buf =
            wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
        struct wl_surface *surf = wl_compositor_create_surface(st.compositor);
        wl_surface_attach(surf, buf, 0, 0);
        wl_surface_damage_buffer(surf, 0, 0, w, h);
        wl_surface_commit(surf);
        wl_display_roundtrip(dpy);
        if (!send_token(b_c2p[1], '1') || !wait_token(b_p2c[0], '1')) _exit(32);

        /* Receive pointer enter on surfB, scroll wheel, Shift+KEY_A (evdev repeat filtered),
         * CapsLock, KEY_B hold+release, then kbd_leave on click-to-focus to surfA.
         */
        while (st.kbd_leave_count < 1) {
            if (wl_display_dispatch(dpy) < 0) _exit(33);
        }
        /* Keys sent to surfB: LShift down, KEY_A down, KEY_A up (evdev val=2 ignored!), Caps down,
         * Caps up, LShift up, KEY_B down, KEY_B up => exactly 8 wl_keyboard.key events.
         */
        if (st.ptr_enter_count < 1 || st.ptr_axis_count < 1 || st.last_axis_discrete != -1 ||
            st.last_axis_val != -15 || st.kbd_enter_count < 1 || st.kbd_key_count != 8 ||
            st.kbd_mods_count < 3 || st.last_mods_locked != 2u || st.last_mods_depressed != 0u) {
            _exit(34);
        }
        if (!send_token(b_c2p[1], '2') || !wait_token(b_p2c[0], '2')) _exit(35);

        /* Wait for keyboard focus fallback after Client A disconnects. */
        int kbd_enters = st.kbd_enter_count;
        while (st.kbd_enter_count <= kbd_enters) {
            if (wl_display_dispatch(dpy) < 0) _exit(36);
        }
        if (!send_token(b_c2p[1], '3') || !wait_token(b_p2c[0], '3')) _exit(37);

        munmap(map, bytes);
        close(fd);
        wl_buffer_destroy(buf);
        wl_shm_pool_destroy(pool);
        wl_surface_destroy(surf);
        wl_keyboard_release(st.keyboard);
        wl_pointer_release(st.pointer);
        wl_seat_release(st.seat);
        wl_shm_destroy(st.shm);
        wl_compositor_destroy(st.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }

    close(b_c2p[1]);
    close(b_p2c[0]);
    assert(pump_until_token(compositor, b_c2p[0]) == '1');
    uint32_t id_b = compositor.mapped_surface_id_at(1);
    assert(id_b != 0 && id_b != id_a);
    assert(compositor.keyboard_focus_surface_id() == id_b);
    assert(send_token(a_p2c[1], '1'));
    assert(send_token(b_p2c[1], '1'));

    auto send_abs = [&](int32_t x, int32_t y) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_ABS;
        e.x = x;
        e.y = y;
        compositor.feed_input_event(e);
    };
    auto send_btn = [&](uint16_t code, int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_BUTTON;
        e.code = code;
        e.value = val;
        compositor.feed_input_event(e);
    };
    auto send_key = [&](uint16_t code, int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_KEY;
        e.code = code;
        e.value = val;
        compositor.feed_input_event(e);
    };

    /* 1. Move into surfA's click-through hole (70, 70) -> no pointer focus. */
    send_abs(70, 70);
    assert(compositor.pointer_focus_surface_id() == 0);
    /* Move into exposed surfA at (115, 75) -> local (51, 11) -> enters surfA. */
    send_abs(115, 75);
    assert(compositor.pointer_focus_surface_id() == id_a);
    assert(pump_until_token(compositor, a_c2p[0]) == '2');
    assert(send_token(a_p2c[1], '2'));

    /* 2. Move onto overlapping surfB at (150, 140) -> leaves surfA, enters surfB; scroll + keys. */
    send_abs(150, 140);
    assert(compositor.pointer_focus_surface_id() == id_b);
    assert(pump_until_token(compositor, a_c2p[0]) == '3');

    struct gfx_input_event scr{};
    scr.type = GFX_INPUT_POINTER_SCROLL;
    scr.dy = 1; /* scroll up -> Wayland vertical -15, discrete -1 */
    compositor.feed_input_event(scr);

    send_key(KEY_LEFTSHIFT, 1);
    send_key(KEY_A, 1);
    send_key(KEY_A, 2); /* evdev repeat must be filtered from wl_keyboard.key */
    send_key(KEY_A, 0);
    send_key(KEY_CAPSLOCK, 1);
    send_key(KEY_CAPSLOCK, 0);
    send_key(KEY_LEFTSHIFT, 0);

    /* 3. Hold KEY_B and pump event loop to verify compositor key repeat timer fires >= 2 ticks. */
    uint64_t ticks_before = compositor.stats().key_repeat_ticks;
    send_key(KEY_B, 1);
    for (int i = 0; i < 15 && compositor.stats().key_repeat_ticks < ticks_before + 2; i++) {
        compositor.step(15);
    }
    assert(compositor.stats().key_repeat_ticks >= ticks_before + 2);
    send_key(KEY_B, 0);
    uint64_t ticks_after_release = compositor.stats().key_repeat_ticks;
    compositor.step(30);
    assert(compositor.stats().key_repeat_ticks == ticks_after_release);

    /* Update key repeat parameters dynamically. */
    compositor.set_key_repeat(30, 250);
    assert(compositor.repeat_rate() == 30 && compositor.repeat_delay() == 250);

    /* 4. Click-to-focus on exposed surfA at (115, 75) -> raises surfA, focuses Client A, sends KEY_C. */
    send_abs(115, 75);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(compositor.mapped_surface_id_at(1) == id_a);
    assert(compositor.keyboard_focus_surface_id() == id_a);
    send_key(KEY_C, 1);
    send_key(KEY_C, 0);

    assert(send_token(a_p2c[1], '3'));
    assert(pump_until_token(compositor, b_c2p[0]) == '2');
    assert(pump_until_token(compositor, a_c2p[0]) == '4');
    assert(send_token(a_p2c[1], '4'));

    /* 5. Implicit drag grab: press on surfA, drag outside to (400, 400) while held -> stays focused. */
    send_btn(BTN_LEFT, 1);
    send_abs(400, 400);
    assert(compositor.pointer_focus_surface_id() == id_a);
    assert(pump_until_token(compositor, a_c2p[0]) == '5');
    assert(send_token(a_p2c[1], '5'));

    /* Release button at (400, 400) -> pointer leaves surfA. */
    send_btn(BTN_LEFT, 0);
    assert(compositor.pointer_focus_surface_id() == 0);
    assert(pump_until_token(compositor, a_c2p[0]) == '6');
    assert(send_token(a_p2c[1], '6'));

    /* 6. Click on empty backdrop clears keyboard focus. */
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(compositor.keyboard_focus_surface_id() == 0);

    /* 7. Re-enter surfA and click -> custom cyan cursor appears, then NULL hides cursor. */
    send_abs(115, 75);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(compositor.keyboard_focus_surface_id() == id_a);
    assert(pump_until_token(compositor, a_c2p[0]) == '7');
    assert(compositor.step(0) == 0);
    assert(pixel_at(headless, 118, 78) == 0xff00eeffu);
    assert(send_token(a_p2c[1], '7'));

    assert(pump_until_token(compositor, a_c2p[0]) == '8');
    assert(compositor.step(0) == 0);
    assert(!compositor.cursor().visible());
    assert(pixel_at(headless, 118, 78) == 0xff2266aau); /* hidden cursor reveals surfA blue */

    /* 8. Client A disconnects while focused -> focus falls back to surfB and default cursor restores. */
    assert(send_token(a_p2c[1], '8'));
    close(a_c2p[0]);
    close(a_p2c[1]);
    assert(pump_until_exit(compositor, pid_a) == 0);
    assert(compositor.cursor().visible());
    assert(compositor.keyboard_focus_surface_id() == id_b);
    assert(send_token(b_p2c[1], '2'));
    assert(pump_until_token(compositor, b_c2p[0]) == '3');
    assert(send_token(b_p2c[1], '3'));
    close(b_c2p[0]);
    close(b_p2c[1]);
    assert(pump_until_exit(compositor, pid_b) == 0);
    assert(compositor.keyboard_focus_surface_id() == 0);

    compositor.destroy();
    rmdir(tmp_dir);
}

struct XdgTestClient {
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct zxdg_toplevel_decoration_v1 *deco;

    int configure_count;
    int32_t cfg_w;
    int32_t cfg_h;
    bool state_activated;
    bool state_maximized;
    bool state_fullscreen;
    bool state_resizing;
    uint32_t deco_mode;
    int close_count;
    struct zwlr_layer_shell_v1 *layer_shell;

    int32_t buf_w;
    int32_t buf_h;
    uint32_t fill_rgb;
    struct wl_shm_pool *pool;
    struct wl_buffer *buf;
    int shm_fd;
    void *shm_map;
    size_t shm_size;
};

void xdg_test_commit_size(XdgTestClient *c, int32_t w, int32_t h) {
    if (w <= 0) w = c->buf_w > 0 ? c->buf_w : 200;
    if (h <= 0) h = c->buf_h > 0 ? c->buf_h : 120;
    if (c->buf && c->buf_w == w && c->buf_h == h) {
        wl_surface_attach(c->surface, c->buf, 0, 0);
        wl_surface_damage_buffer(c->surface, 0, 0, w, h);
        wl_surface_commit(c->surface);
        return;
    }
    if (c->buf) wl_buffer_destroy(c->buf);
    if (c->pool) wl_shm_pool_destroy(c->pool);
    if (c->shm_map && c->shm_map != MAP_FAILED) munmap(c->shm_map, c->shm_size);
    if (c->shm_fd >= 0) close(c->shm_fd);

    c->buf_w = w;
    c->buf_h = h;
    c->shm_size = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    c->shm_fd = create_shm_fd(c->shm_size);
    c->shm_map = mmap(nullptr, c->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, c->shm_fd, 0);
    fill_u32(static_cast<uint32_t *>(c->shm_map), static_cast<size_t>(w) * static_cast<size_t>(h),
             c->fill_rgb);
    c->pool = wl_shm_create_pool(c->shm, c->shm_fd, static_cast<int32_t>(c->shm_size));
    c->buf = wl_shm_pool_create_buffer(c->pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
    wl_surface_attach(c->surface, c->buf, 0, 0);
    wl_surface_damage_buffer(c->surface, 0, 0, w, h);
    wl_surface_commit(c->surface);
}

void xt_wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}
const struct xdg_wm_base_listener xt_wm_listener = {xt_wm_ping};

void xt_surf_cfg(void *data, struct xdg_surface *xs, uint32_t serial) {
    auto *c = static_cast<XdgTestClient *>(data);
    xdg_surface_ack_configure(xs, serial);
    c->configure_count++;
    xdg_test_commit_size(c, c->cfg_w, c->cfg_h);
}
const struct xdg_surface_listener xt_surf_listener = {xt_surf_cfg};

void xt_tl_cfg(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h, struct wl_array *states) {
    (void)tl;
    auto *c = static_cast<XdgTestClient *>(data);
    c->cfg_w = w;
    c->cfg_h = h;
    c->state_activated = false;
    c->state_maximized = false;
    c->state_fullscreen = false;
    c->state_resizing = false;
    auto *s = static_cast<uint32_t *>(states->data);
    size_t n = states->size / sizeof(uint32_t);
    for (size_t i = 0; i < n; i++) {
        if (s[i] == XDG_TOPLEVEL_STATE_ACTIVATED) c->state_activated = true;
        if (s[i] == XDG_TOPLEVEL_STATE_MAXIMIZED) c->state_maximized = true;
        if (s[i] == XDG_TOPLEVEL_STATE_FULLSCREEN) c->state_fullscreen = true;
        if (s[i] == XDG_TOPLEVEL_STATE_RESIZING) c->state_resizing = true;
    }
}
void xt_tl_close(void *data, struct xdg_toplevel *tl) {
    (void)tl;
    static_cast<XdgTestClient *>(data)->close_count++;
}
void xt_tl_bounds(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h) {
    (void)data;
    (void)tl;
    (void)w;
    (void)h;
}
void xt_tl_caps(void *data, struct xdg_toplevel *tl, struct wl_array *caps) {
    (void)data;
    (void)tl;
    (void)caps;
}
const struct xdg_toplevel_listener xt_tl_listener = {
    xt_tl_cfg, xt_tl_close, xt_tl_bounds, xt_tl_caps,
};

void xt_deco_cfg(void *data, struct zxdg_toplevel_decoration_v1 *dec, uint32_t mode) {
    (void)dec;
    static_cast<XdgTestClient *>(data)->deco_mode = mode;
}
const struct zxdg_toplevel_decoration_v1_listener xt_deco_listener = {xt_deco_cfg};

void xt_reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                   uint32_t version) {
    auto *c = static_cast<XdgTestClient *>(data);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        c->compositor = static_cast<struct wl_compositor *>(
            wl_registry_bind(reg, name, &wl_compositor_interface, version < 4u ? version : 4u));
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        c->shm = static_cast<struct wl_shm *>(
            wl_registry_bind(reg, name, &wl_shm_interface, version < 1u ? version : 1u));
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        c->seat = static_cast<struct wl_seat *>(
            wl_registry_bind(reg, name, &wl_seat_interface, version < 7u ? version : 7u));
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        c->wm_base = static_cast<struct xdg_wm_base *>(
            wl_registry_bind(reg, name, &xdg_wm_base_interface, version < 6u ? version : 6u));
        xdg_wm_base_add_listener(c->wm_base, &xt_wm_listener, c);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        c->deco_mgr = static_cast<struct zxdg_decoration_manager_v1 *>(
            wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u));
    }
}
const struct wl_registry_listener xt_reg_listener = {xt_reg_global, on_registry_remove};

void test_xdg_wm_move_resize_maximize_minimize_close_and_decorations() {
    /* 1. Direct unit check of SSD hit testing geometry. */
    assert(comp::ssd_hit_test(100, 100, 80, 80, 220, 120, false) == comp::WindowHit::Content);
    assert(comp::ssd_hit_test(100, 60, 80, 80, 220, 120, false) == comp::WindowHit::Titlebar);
    assert(comp::ssd_hit_test(290, 60, 80, 80, 220, 120, false) == comp::WindowHit::BtnClose);
    assert(comp::ssd_hit_test(245, 60, 80, 80, 220, 120, false) == comp::WindowHit::BtnMaximize);
    assert(comp::ssd_hit_test(205, 60, 80, 80, 220, 120, false) == comp::WindowHit::BtnMinimize);
    assert(comp::ssd_hit_test(301, 201, 80, 80, 220, 120, false) ==
           comp::WindowHit::ResizeBottomRight);
    assert(comp::ssd_hit_test(79, 130, 80, 80, 220, 120, false) == comp::WindowHit::ResizeLeft);
    assert(comp::ssd_hit_test(79, 130, 80, 80, 220, 120, true) == comp::WindowHit::None);

    char tmp_dir[] = "/tmp/brisa-comp-wm-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "WM-1"));

    comp::CompositorConfig cfg{};
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);

    int w1_c2p[2] = {-1, -1}, w2_c2p[2] = {-1, -1};
    assert(pipe(w1_c2p) == 0 && pipe(w2_c2p) == 0);

    /* Client 1: xdg_toplevel accepting default SSD (220x120, blue). Auto-resizes on configure
     * and exits cleanly when xdg_toplevel.close arrives.
     */
    pid_t pid1 = fork();
    assert(pid1 >= 0);
    if (pid1 == 0) {
        close(w1_c2p[0]);
        close(w2_c2p[0]);
        close(w2_c2p[1]);
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) _exit(10);
        XdgTestClient c{};
        c.shm_fd = -1;
        c.buf_w = 220;
        c.buf_h = 120;
        c.fill_rgb = 0x00225599u;
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &xt_reg_listener, &c);
        wl_display_roundtrip(dpy);
        if (!c.compositor || !c.shm || !c.wm_base || !c.deco_mgr) _exit(11);

        c.surface = wl_compositor_create_surface(c.compositor);
        c.xdg_surface = xdg_wm_base_get_xdg_surface(c.wm_base, c.surface);
        xdg_surface_add_listener(c.xdg_surface, &xt_surf_listener, &c);
        c.toplevel = xdg_surface_get_toplevel(c.xdg_surface);
        xdg_toplevel_add_listener(c.toplevel, &xt_tl_listener, &c);
        xdg_toplevel_set_title(c.toplevel, "Editor");
        xdg_toplevel_set_min_size(c.toplevel, 150, 90);
        c.deco = zxdg_decoration_manager_v1_get_toplevel_decoration(c.deco_mgr, c.toplevel);
        zxdg_toplevel_decoration_v1_add_listener(c.deco, &xt_deco_listener, &c);
        wl_surface_commit(c.surface);

        while (c.configure_count < 1) {
            if (wl_display_dispatch(dpy) < 0) _exit(12);
        }
        if (c.deco_mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE) _exit(13);
        wl_display_roundtrip(dpy);
        if (!send_token(w1_c2p[1], '1')) _exit(14);

        while (c.close_count == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(15);
        }
        if (!send_token(w1_c2p[1], 'C')) _exit(16);

        if (c.buf) wl_buffer_destroy(c.buf);
        if (c.pool) wl_shm_pool_destroy(c.pool);
        if (c.shm_map && c.shm_map != MAP_FAILED) munmap(c.shm_map, c.shm_size);
        if (c.shm_fd >= 0) close(c.shm_fd);
        zxdg_toplevel_decoration_v1_destroy(c.deco);
        xdg_toplevel_destroy(c.toplevel);
        xdg_surface_destroy(c.xdg_surface);
        wl_surface_destroy(c.surface);
        zxdg_decoration_manager_v1_destroy(c.deco_mgr);
        xdg_wm_base_destroy(c.wm_base);
        wl_shm_destroy(c.shm);
        wl_compositor_destroy(c.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }
    close(w1_c2p[1]);
    assert(pump_until_token(compositor, w1_c2p[0]) == '1');
    assert(compositor.step(0) == 0);
    uint32_t id1 = compositor.mapped_surface_id_at(0);
    assert(id1 != 0);
    assert(compositor.surface_has_ssd(id1));

    /* Client 2: xdg_toplevel explicitly requesting CLIENT_SIDE decorations (180x110, green). */
    pid_t pid2 = fork();
    assert(pid2 >= 0);
    if (pid2 == 0) {
        close(w2_c2p[0]);
        close(w1_c2p[0]);
        struct wl_display *dpy = wl_display_connect(nullptr);
        if (!dpy) _exit(20);
        XdgTestClient c{};
        c.shm_fd = -1;
        c.buf_w = 180;
        c.buf_h = 110;
        c.fill_rgb = 0x00228844u;
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &xt_reg_listener, &c);
        wl_display_roundtrip(dpy);
        if (!c.compositor || !c.shm || !c.wm_base || !c.deco_mgr) _exit(21);

        c.surface = wl_compositor_create_surface(c.compositor);
        c.xdg_surface = xdg_wm_base_get_xdg_surface(c.wm_base, c.surface);
        xdg_surface_add_listener(c.xdg_surface, &xt_surf_listener, &c);
        c.toplevel = xdg_surface_get_toplevel(c.xdg_surface);
        xdg_toplevel_add_listener(c.toplevel, &xt_tl_listener, &c);
        c.deco = zxdg_decoration_manager_v1_get_toplevel_decoration(c.deco_mgr, c.toplevel);
        zxdg_toplevel_decoration_v1_add_listener(c.deco, &xt_deco_listener, &c);
        zxdg_toplevel_decoration_v1_set_mode(c.deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
        wl_surface_commit(c.surface);

        while (c.configure_count < 1) {
            if (wl_display_dispatch(dpy) < 0) _exit(22);
        }
        if (c.deco_mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE) _exit(23);
        wl_display_roundtrip(dpy);
        if (!send_token(w2_c2p[1], '1')) _exit(24);

        while (c.close_count == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(25);
        }
        if (c.buf) wl_buffer_destroy(c.buf);
        if (c.pool) wl_shm_pool_destroy(c.pool);
        if (c.shm_map && c.shm_map != MAP_FAILED) munmap(c.shm_map, c.shm_size);
        if (c.shm_fd >= 0) close(c.shm_fd);
        zxdg_toplevel_decoration_v1_destroy(c.deco);
        xdg_toplevel_destroy(c.toplevel);
        xdg_surface_destroy(c.xdg_surface);
        wl_surface_destroy(c.surface);
        zxdg_decoration_manager_v1_destroy(c.deco_mgr);
        xdg_wm_base_destroy(c.wm_base);
        wl_shm_destroy(c.shm);
        wl_compositor_destroy(c.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }
    close(w2_c2p[1]);
    assert(pump_until_token(compositor, w2_c2p[0]) == '1');
    assert(compositor.step(0) == 0);
    uint32_t id2 = compositor.mapped_surface_id_at(1);
    assert(id2 != 0 && id2 != id1);
    assert(!compositor.surface_has_ssd(id2));

    auto send_abs = [&](int32_t x, int32_t y) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_ABS;
        e.x = x;
        e.y = y;
        compositor.feed_input_event(e);
    };
    auto send_btn = [&](uint16_t code, int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_BUTTON;
        e.code = code;
        e.value = val;
        compositor.feed_input_event(e);
    };
    auto send_key = [&](uint16_t code, int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_KEY;
        e.code = code;
        e.value = val;
        compositor.feed_input_event(e);
    };
    auto pump_ms = [&](int loops) {
        for (int i = 0; i < loops; i++) {
            compositor.step(5);
        }
    };

    /* 2. Interactive move via SSD titlebar drag on win1 (initially at 64,64; titlebar y=[32..64)). */
    send_abs(100, 48);
    send_btn(BTN_LEFT, 1);
    send_abs(160, 88); /* +60, +40 -> content moves to (124, 104) */
    send_btn(BTN_LEFT, 0);
    pump_ms(5);
    gfx::Rect g1 = compositor.surface_geometry_by_id(id1);
    assert(g1.x == 124 && g1.y == 104 && g1.w == 220 && g1.h == 120);
    assert(compositor.mapped_surface_id_at(1) == id1); /* raised on top of win2 */
    assert(pixel_at(headless, 124, 104 - comp::SSD_TITLEBAR_HEIGHT - 1) ==
           gfx::Color::rgb(96, 165, 250).to_argb()); /* active SSD border */

    /* 3. Interactive resize via bottom-right corner (+50, +30 -> 270x150). */
    send_abs(124 + 220, 104 + 120);
    send_btn(BTN_LEFT, 1);
    send_abs(124 + 220 + 50, 104 + 120 + 30);
    send_btn(BTN_LEFT, 0);
    pump_ms(12);
    g1 = compositor.surface_geometry_by_id(id1);
    assert(g1.x == 124 && g1.y == 104 && g1.w == 270 && g1.h == 150);

    /* 4. Interactive resize via LEFT edge (-30 px -> x=94, w=300, right edge anchored at 394!). */
    send_abs(123, 150);
    send_btn(BTN_LEFT, 1);
    send_abs(93, 150);
    send_btn(BTN_LEFT, 0);
    pump_ms(12);
    g1 = compositor.surface_geometry_by_id(id1);
    assert(g1.x == 94 && g1.w == 300 && g1.x + g1.w == 394);

    /* 5. Maximize & unmaximize via SSD Maximize button click. */
    int32_t max_btn_x = g1.x + g1.w - comp::SSD_BUTTON_WIDTH - comp::SSD_BUTTON_WIDTH / 2;
    int32_t btn_y = g1.y - comp::SSD_TITLEBAR_HEIGHT / 2;
    send_abs(max_btn_x, btn_y);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    pump_ms(12);
    assert(compositor.surface_is_maximized(id1));
    g1 = compositor.surface_geometry_by_id(id1);
    assert(g1.x == 0 && g1.y == comp::SSD_TITLEBAR_HEIGHT && g1.w == 640 &&
           g1.h == 480 - comp::SSD_TITLEBAR_HEIGHT);

    /* Click Maximize button again in maximized position -> restores (94, 104, 300, 150). */
    send_abs(640 - comp::SSD_BUTTON_WIDTH - comp::SSD_BUTTON_WIDTH / 2,
             comp::SSD_TITLEBAR_HEIGHT / 2);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    pump_ms(12);
    assert(!compositor.surface_is_maximized(id1));
    g1 = compositor.surface_geometry_by_id(id1);
    assert(g1.x == 94 && g1.y == 104 && g1.w == 300 && g1.h == 150);

    /* 6. Minimize via SSD Minimize button -> win1 hidden and focus moves to win2; then restore. */
    int32_t min_btn_x = g1.x + g1.w - comp::SSD_BUTTON_WIDTH * 2 - comp::SSD_BUTTON_WIDTH / 2;
    send_abs(min_btn_x, g1.y - comp::SSD_TITLEBAR_HEIGHT / 2);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    pump_ms(6);
    assert(compositor.surface_is_minimized(id1));
    assert(compositor.keyboard_focus_surface_id() == id2);

    assert(compositor.restore_surface_by_id(id1));
    pump_ms(6);
    assert(!compositor.surface_is_minimized(id1));
    assert(compositor.keyboard_focus_surface_id() == id1);

    /* 7. Alt+Tab cycles focus & z-order from win1 to win2; Alt+Left drags CSD win2 cleanly. */
    send_key(KEY_LEFTALT, 1);
    send_key(KEY_TAB, 1);
    send_key(KEY_TAB, 0);
    pump_ms(6);
    assert(compositor.keyboard_focus_surface_id() == id2);
    assert(compositor.mapped_surface_id_at(1) == id2);

    gfx::Rect g2_before = compositor.surface_geometry_by_id(id2);
    send_abs(g2_before.x + 20, g2_before.y + 20);
    send_btn(BTN_LEFT, 1); /* Alt still held -> CSD move grab */
    send_abs(g2_before.x + 120, g2_before.y + 80);
    send_btn(BTN_LEFT, 0);
    send_key(KEY_LEFTALT, 0);
    pump_ms(6);
    gfx::Rect g2_after = compositor.surface_geometry_by_id(id2);
    assert(g2_after.x == g2_before.x + 100 && g2_after.y == g2_before.y + 60);

    /* 8. Alt+F4 closes focused CSD win2 cleanly. */
    send_key(KEY_LEFTALT, 1);
    send_key(KEY_F4, 1);
    send_key(KEY_F4, 0);
    send_key(KEY_LEFTALT, 0);
    assert(pump_until_exit(compositor, pid2) == 0);
    close(w2_c2p[0]);
    assert(compositor.keyboard_focus_surface_id() == id1);

    /* 9. Hover SSD Close button (red highlight #c42b1c), then click -> closes SSD win1 cleanly. */
    g1 = compositor.surface_geometry_by_id(id1);
    int32_t close_x = g1.x + g1.w - comp::SSD_BUTTON_WIDTH / 2;
    int32_t close_y = g1.y - comp::SSD_TITLEBAR_HEIGHT / 2;
    send_abs(close_x, close_y);
    pump_ms(4);
    assert(pixel_at(headless, g1.x + g1.w - 4, g1.y - comp::SSD_TITLEBAR_HEIGHT + 4) ==
           gfx::Color::rgb(196, 43, 28).to_argb());
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(pump_until_token(compositor, w1_c2p[0]) == 'C');
    close(w1_c2p[0]);
    assert(pump_until_exit(compositor, pid1) == 0);
    assert(compositor.stats().mapped_surfaces == 0);
    uint32_t wm_backdrop = gfx::Color::rgb(18, 28, 46).to_argb();
    assert(pixel_at(headless, g1.x + g1.w - 4, g1.y - comp::SSD_TITLEBAR_HEIGHT + 4) ==
           wm_backdrop);
    assert(pixel_at(headless, g1.x - 1, g1.y - comp::SSD_TITLEBAR_HEIGHT - 1) == wm_backdrop);
    assert(pixel_at(headless, g1.x + g1.w, g1.y + g1.h) == wm_backdrop);
    send_abs(10, 10);
    pump_ms(4);
    assert(pixel_at(headless, g1.x + 10, g1.y - comp::SSD_TITLEBAR_HEIGHT / 2) == wm_backdrop);
    assert(pixel_at(headless, g1.x + g1.w - 4, g1.y - comp::SSD_TITLEBAR_HEIGHT + 4) ==
           wm_backdrop);
    assert(pixel_at(headless, g1.x - 1, g1.y - comp::SSD_TITLEBAR_HEIGHT - 1) == wm_backdrop);
    assert(pixel_at(headless, g1.x + g1.w, g1.y + g1.h) == wm_backdrop);
    assert(pixel_at(headless, g1.x + 20, g1.y + 20) == wm_backdrop);

    compositor.destroy();
    rmdir(tmp_dir);
}

struct FsBarState {
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;
    struct wl_shm_pool *pool;
    struct wl_buffer *buf;
    int shm_fd;
    void *shm_map;
    size_t shm_size;
    struct wl_shm *shm;
    int configured;
};

void fs_bar_cfg(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w,
                uint32_t h) {
    auto *b = static_cast<FsBarState *>(data);
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    int32_t bw = w > 0 ? static_cast<int32_t>(w) : 640;
    int32_t bh = h > 0 ? static_cast<int32_t>(h) : 48;
    if (!b->buf) {
        b->shm_size = static_cast<size_t>(bw) * static_cast<size_t>(bh) * 4u;
        b->shm_fd = create_shm_fd(b->shm_size);
        b->shm_map = mmap(nullptr, b->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, b->shm_fd, 0);
        fill_u32(static_cast<uint32_t *>(b->shm_map), static_cast<size_t>(bw) * static_cast<size_t>(bh),
                 0x202020u);
        b->pool = wl_shm_create_pool(b->shm, b->shm_fd, static_cast<int32_t>(b->shm_size));
        b->buf = wl_shm_pool_create_buffer(b->pool, 0, bw, bh, bw * 4, WL_SHM_FORMAT_XRGB8888);
    }
    wl_surface_attach(b->surface, b->buf, 0, 0);
    wl_surface_damage_buffer(b->surface, 0, 0, bw, bh);
    wl_surface_commit(b->surface);
    b->configured++;
}
void fs_bar_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    (void)data;
    (void)ls;
}
const struct zwlr_layer_surface_v1_listener fs_bar_listener = {fs_bar_cfg, fs_bar_closed};

void fs_reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                   uint32_t version) {
    auto *c = static_cast<XdgTestClient *>(data);
    if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        c->layer_shell = static_cast<struct zwlr_layer_shell_v1 *>(
            wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, version < 4u ? version : 4u));
        return;
    }
    xt_reg_global(data, reg, name, iface, version);
}
const struct wl_registry_listener fs_reg_listener = {fs_reg_global, on_registry_remove};

void test_fullscreen_restore_maximized_and_snapped() {
    char tmp_dir[] = "/tmp/brisa-comp-fs-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "FS-1"));

    comp::CompositorConfig cfg{};
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));

    int c2p[2];
    int p2c[2];
    assert(pipe(c2p) == 0 && pipe(p2c) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(c2p[0]);
        close(p2c[1]);

        struct wl_display *dpy = wl_display_connect("wayland-0");
        if (!dpy) _exit(2);

        XdgTestClient c{};
        c.shm_fd = -1;
        c.fill_rgb = 0x336699u;
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &fs_reg_listener, &c);
        wl_display_roundtrip(dpy);
        if (!c.compositor || !c.shm || !c.wm_base || !c.deco_mgr || !c.layer_shell) _exit(3);

        /* Reserve a 48 px bottom taskbar so work_area is 640x432 (distinct from 640x480 output). */
        FsBarState bar{};
        bar.shm_fd = -1;
        bar.shm = c.shm;
        bar.surface = wl_compositor_create_surface(c.compositor);
        bar.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
            c.layer_shell, bar.surface, nullptr, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "test-bar");
        zwlr_layer_surface_v1_add_listener(bar.layer_surface, &fs_bar_listener, &bar);
        zwlr_layer_surface_v1_set_anchor(bar.layer_surface,
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                             ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                             ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_size(bar.layer_surface, 0, 48);
        zwlr_layer_surface_v1_set_exclusive_zone(bar.layer_surface, 48);
        wl_surface_commit(bar.surface);
        while (bar.configured < 1) {
            if (wl_display_dispatch(dpy) < 0) _exit(4);
        }
        wl_display_roundtrip(dpy);

        c.surface = wl_compositor_create_surface(c.compositor);
        c.xdg_surface = xdg_wm_base_get_xdg_surface(c.wm_base, c.surface);
        xdg_surface_add_listener(c.xdg_surface, &xt_surf_listener, &c);
        c.toplevel = xdg_surface_get_toplevel(c.xdg_surface);
        xdg_toplevel_add_listener(c.toplevel, &xt_tl_listener, &c);
        c.deco = zxdg_decoration_manager_v1_get_toplevel_decoration(c.deco_mgr, c.toplevel);
        zxdg_toplevel_decoration_v1_add_listener(c.deco, &xt_deco_listener, &c);
        wl_surface_commit(c.surface);

        auto wait_cfg = [&](int prev) -> bool {
            while (c.configure_count <= prev) {
                if (wl_display_dispatch(dpy) < 0) return false;
            }
            wl_display_roundtrip(dpy);
            return true;
        };
        auto sync_parent = [&](char tok) -> bool {
            if (!send_token(c2p[1], tok)) return false;
            char ack = 0;
            return read(p2c[0], &ack, 1) == 1 && ack == tok;
        };

        if (!wait_cfg(0)) _exit(5);
        if (c.deco_mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE) _exit(6);
        if (!sync_parent('0')) _exit(7);

        const int32_t max_h = 432 - comp::SSD_TITLEBAR_HEIGHT;

        /* 1. Maximized -> Fullscreen -> Unfullscreen -> Unmaximize (BUG-061 / #93). */
        int prev = c.configure_count;
        xdg_toplevel_set_maximized(c.toplevel);
        if (!wait_cfg(prev)) _exit(10);
        if (c.cfg_w != 640 || c.cfg_h != max_h || !c.state_maximized || c.state_fullscreen) _exit(11);
        if (!sync_parent('1')) _exit(12);

        prev = c.configure_count;
        xdg_toplevel_set_fullscreen(c.toplevel, nullptr);
        if (!wait_cfg(prev)) _exit(13);
        if (c.cfg_w != 640 || c.cfg_h != 480 || !c.state_maximized || !c.state_fullscreen) _exit(14);
        if (!sync_parent('2')) _exit(15);

        prev = c.configure_count;
        xdg_toplevel_unset_fullscreen(c.toplevel);
        if (!wait_cfg(prev)) _exit(16);
        if (c.cfg_w != 640 || c.cfg_h != max_h || !c.state_maximized || c.state_fullscreen) _exit(17);
        if (!sync_parent('3')) _exit(18);

        prev = c.configure_count;
        xdg_toplevel_unset_maximized(c.toplevel);
        if (!wait_cfg(prev)) _exit(19);
        if (c.cfg_w != 200 || c.cfg_h != 120 || c.state_maximized || c.state_fullscreen) _exit(20);
        if (!sync_parent('4')) _exit(21);

        /* 2. Snapped (LeftHalf) -> Fullscreen -> Unfullscreen -> Unsnap (None). */
        prev = c.configure_count;
        if (!sync_parent('5')) _exit(22); /* parent snaps LeftHalf */
        if (!wait_cfg(prev)) _exit(23);
        if (c.cfg_w != 320 || c.cfg_h != max_h || c.state_maximized || c.state_fullscreen) _exit(24);
        if (!sync_parent('6')) _exit(25);

        prev = c.configure_count;
        xdg_toplevel_set_fullscreen(c.toplevel, nullptr);
        if (!wait_cfg(prev)) _exit(26);
        if (c.cfg_w != 640 || c.cfg_h != 480 || c.state_maximized || !c.state_fullscreen) _exit(27);
        if (!sync_parent('7')) _exit(28);

        prev = c.configure_count;
        xdg_toplevel_unset_fullscreen(c.toplevel);
        if (!wait_cfg(prev)) _exit(29);
        if (c.cfg_w != 320 || c.cfg_h != max_h || c.state_maximized || c.state_fullscreen) _exit(30);
        if (!sync_parent('8')) _exit(31);

        prev = c.configure_count;
        if (!sync_parent('9')) _exit(32); /* parent unsnaps None */
        if (!wait_cfg(prev)) _exit(33);
        if (c.cfg_w != 200 || c.cfg_h != 120 || c.state_maximized || c.state_fullscreen) _exit(34);
        if (!sync_parent('A')) _exit(35);

        /* 3. Maximized -> Fullscreen -> Unmaximize while fullscreen -> Unfullscreen. */
        prev = c.configure_count;
        xdg_toplevel_set_maximized(c.toplevel);
        if (!wait_cfg(prev)) _exit(36);
        prev = c.configure_count;
        xdg_toplevel_set_fullscreen(c.toplevel, nullptr);
        if (!wait_cfg(prev)) _exit(37);
        prev = c.configure_count;
        xdg_toplevel_unset_maximized(c.toplevel);
        if (!wait_cfg(prev)) _exit(38);
        if (c.cfg_w != 640 || c.cfg_h != 480 || c.state_maximized || !c.state_fullscreen) _exit(39);
        if (!sync_parent('B')) _exit(40);

        prev = c.configure_count;
        xdg_toplevel_unset_fullscreen(c.toplevel);
        if (!wait_cfg(prev)) _exit(41);
        if (c.cfg_w != 200 || c.cfg_h != 120 || c.state_maximized || c.state_fullscreen) _exit(42);
        if (!sync_parent('C')) _exit(43);

        /* 4. Snapped (LeftHalf) -> Maximize -> Unmaximize preserves floating geometry. */
        prev = c.configure_count;
        if (!sync_parent('D')) _exit(44); /* parent snaps LeftHalf */
        if (!wait_cfg(prev)) _exit(45);
        prev = c.configure_count;
        if (!sync_parent('E')) _exit(46); /* parent snaps Maximize */
        if (!wait_cfg(prev)) _exit(47);
        if (c.cfg_w != 640 || c.cfg_h != max_h || !c.state_maximized || c.state_fullscreen) _exit(48);
        prev = c.configure_count;
        xdg_toplevel_unset_maximized(c.toplevel);
        if (!wait_cfg(prev)) _exit(49);
        if (c.cfg_w != 200 || c.cfg_h != 120 || c.state_maximized || c.state_fullscreen) _exit(50);
        if (!sync_parent('F')) _exit(51);

        /* 5. Floating -> Fullscreen -> Snap (LeftHalf) -> Unsnap preserves floating geometry. */
        prev = c.configure_count;
        xdg_toplevel_set_fullscreen(c.toplevel, nullptr);
        if (!wait_cfg(prev)) _exit(52);
        prev = c.configure_count;
        if (!sync_parent('G')) _exit(53); /* parent snaps LeftHalf directly from fullscreen */
        if (!wait_cfg(prev)) _exit(54);
        while (c.cfg_w != 320 || c.cfg_h != max_h || c.state_fullscreen) {
            if (wl_display_dispatch(dpy) < 0) _exit(55);
        }
        wl_display_roundtrip(dpy);
        prev = c.configure_count;
        if (!sync_parent('H')) _exit(56); /* parent unsnaps None */
        if (!wait_cfg(prev)) _exit(57);
        if (c.cfg_w != 200 || c.cfg_h != 120 || c.state_maximized || c.state_fullscreen) _exit(58);
        if (!sync_parent('I')) _exit(59);

        if (c.buf) wl_buffer_destroy(c.buf);
        if (c.pool) wl_shm_pool_destroy(c.pool);
        if (c.shm_map && c.shm_map != MAP_FAILED) munmap(c.shm_map, c.shm_size);
        if (c.shm_fd >= 0) close(c.shm_fd);
        zxdg_toplevel_decoration_v1_destroy(c.deco);
        xdg_toplevel_destroy(c.toplevel);
        xdg_surface_destroy(c.xdg_surface);
        wl_surface_destroy(c.surface);
        if (bar.buf) wl_buffer_destroy(bar.buf);
        if (bar.pool) wl_shm_pool_destroy(bar.pool);
        if (bar.shm_map && bar.shm_map != MAP_FAILED) munmap(bar.shm_map, bar.shm_size);
        if (bar.shm_fd >= 0) close(bar.shm_fd);
        zwlr_layer_surface_v1_destroy(bar.layer_surface);
        wl_surface_destroy(bar.surface);
        zwlr_layer_shell_v1_destroy(c.layer_shell);
        zxdg_decoration_manager_v1_destroy(c.deco_mgr);
        xdg_wm_base_destroy(c.wm_base);
        wl_shm_destroy(c.shm);
        wl_compositor_destroy(c.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        close(c2p[1]);
        close(p2c[0]);
        _exit(0);
    }

    close(c2p[1]);
    close(p2c[0]);

    const int32_t max_h = 432 - comp::SSD_TITLEBAR_HEIGHT;
    auto ack = [&](char expected) {
        assert(pump_until_token(compositor, c2p[0]) == expected);
        assert(compositor.step(0) == 0);
    };
    auto reply = [&](char tok) { assert(send_token(p2c[1], tok)); };

    ack('0');
    gfx::Rect wa = compositor.output_work_area();
    assert(wa.x == 0 && wa.y == 0 && wa.w == 640 && wa.h == 432);
    /* Find the xdg_toplevel surface (not the layer bar). */
    uint32_t id = 0;
    for (size_t z = 0; z < 4; z++) {
        uint32_t sid = compositor.mapped_surface_id_at(z);
        if (sid != 0 && compositor.surface_has_ssd(sid)) {
            id = sid;
            break;
        }
    }
    assert(id != 0);
    assert(compositor.move_surface_by_id(id, 80, 90));
    gfx::Rect g = compositor.surface_geometry_by_id(id);
    assert(g.x == 80 && g.y == 90 && g.w == 200 && g.h == 120);
    reply('0');

    /* 1. Maximized -> Fullscreen -> Unfullscreen -> Unmaximize */
    ack('1');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_is_maximized(id) && compositor.surface_has_ssd(id));
    assert(g.x == 0 && g.y == comp::SSD_TITLEBAR_HEIGHT && g.w == 640 && g.h == max_h);
    reply('1');

    ack('2');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_is_maximized(id) && !compositor.surface_has_ssd(id));
    assert(g.x == 0 && g.y == 0 && g.w == 640 && g.h == 480);
    reply('2');

    ack('3');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_is_maximized(id) && compositor.surface_has_ssd(id));
    assert(g.x == 0 && g.y == comp::SSD_TITLEBAR_HEIGHT && g.w == 640 && g.h == max_h);
    reply('3');

    ack('4');
    g = compositor.surface_geometry_by_id(id);
    assert(!compositor.surface_is_maximized(id) && compositor.surface_has_ssd(id));
    assert(g.x == 80 && g.y == 90 && g.w == 200 && g.h == 120);
    reply('4');

    /* 2. Snapped (LeftHalf) -> Fullscreen -> Unfullscreen -> Unsnap */
    ack('5');
    assert(compositor.snap_surface_by_id(id, static_cast<uint32_t>(comp::SnapZone::LeftHalf)));
    reply('5');

    ack('6');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_snap_zone(id) == static_cast<uint32_t>(comp::SnapZone::LeftHalf));
    assert(!compositor.surface_is_maximized(id) && compositor.surface_has_ssd(id));
    assert(g.x == 0 && g.y == comp::SSD_TITLEBAR_HEIGHT && g.w == 320 && g.h == max_h);
    reply('6');

    ack('7');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_snap_zone(id) == static_cast<uint32_t>(comp::SnapZone::LeftHalf));
    assert(!compositor.surface_has_ssd(id));
    assert(g.x == 0 && g.y == 0 && g.w == 640 && g.h == 480);
    reply('7');

    ack('8');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_snap_zone(id) == static_cast<uint32_t>(comp::SnapZone::LeftHalf));
    assert(!compositor.surface_is_maximized(id) && compositor.surface_has_ssd(id));
    assert(g.x == 0 && g.y == comp::SSD_TITLEBAR_HEIGHT && g.w == 320 && g.h == max_h);
    reply('8');

    ack('9');
    assert(compositor.snap_surface_by_id(id, static_cast<uint32_t>(comp::SnapZone::None)));
    reply('9');

    ack('A');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_snap_zone(id) == static_cast<uint32_t>(comp::SnapZone::None));
    assert(g.x == 80 && g.y == 90 && g.w == 200 && g.h == 120);
    reply('A');

    /* 3. Maximized -> Fullscreen -> Unmaximize while fullscreen -> Unfullscreen */
    ack('B');
    g = compositor.surface_geometry_by_id(id);
    assert(!compositor.surface_is_maximized(id) && !compositor.surface_has_ssd(id));
    assert(g.x == 0 && g.y == 0 && g.w == 640 && g.h == 480);
    reply('B');

    ack('C');
    g = compositor.surface_geometry_by_id(id);
    assert(!compositor.surface_is_maximized(id) && compositor.surface_has_ssd(id));
    assert(g.x == 80 && g.y == 90 && g.w == 200 && g.h == 120);
    reply('C');

    /* 4. Snapped -> Maximize -> Unmaximize */
    ack('D');
    assert(compositor.snap_surface_by_id(id, static_cast<uint32_t>(comp::SnapZone::LeftHalf)));
    reply('D');

    ack('E');
    assert(compositor.snap_surface_by_id(id, static_cast<uint32_t>(comp::SnapZone::Maximize)));
    assert(compositor.surface_snap_zone(id) == static_cast<uint32_t>(comp::SnapZone::None));
    assert(compositor.surface_is_maximized(id));
    reply('E');

    ack('F');
    g = compositor.surface_geometry_by_id(id);
    assert(!compositor.surface_is_maximized(id));
    assert(g.x == 80 && g.y == 90 && g.w == 200 && g.h == 120);
    reply('F');

    /* 5. Floating -> Fullscreen -> Snap (LeftHalf) -> Unsnap */
    ack('G');
    assert(compositor.snap_surface_by_id(id, static_cast<uint32_t>(comp::SnapZone::LeftHalf)));
    reply('G');

    ack('H');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_snap_zone(id) == static_cast<uint32_t>(comp::SnapZone::LeftHalf));
    assert(g.x == 0 && g.y == comp::SSD_TITLEBAR_HEIGHT && g.w == 320 && g.h == max_h);
    assert(compositor.snap_surface_by_id(id, static_cast<uint32_t>(comp::SnapZone::None)));
    reply('H');

    ack('I');
    g = compositor.surface_geometry_by_id(id);
    assert(compositor.surface_snap_zone(id) == static_cast<uint32_t>(comp::SnapZone::None));
    assert(g.x == 80 && g.y == 90 && g.w == 200 && g.h == 120);
    reply('I');

    assert(pump_until_exit(compositor, pid) == 0);
    close(c2p[0]);
    close(p2c[1]);
    compositor.destroy();
    rmdir(tmp_dir);
    printf("[PASS] test_fullscreen_restore_maximized_and_snapped\n");
}

struct MultiMonOutInfo {
    uint32_t reg_name;
    struct wl_output *wl_out;
    struct zxdg_output_v1 *xdg_out;
    int32_t geom_x;
    int32_t geom_y;
    int32_t mode_w;
    int32_t mode_h;
    int32_t refresh_mhz;
    int32_t log_x;
    int32_t log_y;
    int32_t log_w;
    int32_t log_h;
    char name[32];
    char xdg_name[32];
    int done_count;
};

struct MultiMonClient {
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct zxdg_output_manager_v1 *out_mgr;
    MultiMonOutInfo outs[4];
    int out_count;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct zxdg_toplevel_decoration_v1 *deco;
    struct wl_buffer *buf;
    struct wl_shm_pool *pool;
    int shm_fd;
    void *shm_map;
    size_t shm_size;
    int32_t cur_w;
    int32_t cur_h;
    int32_t cfg_w;
    int32_t cfg_h;
    int configured;
    uint32_t entered_mask;
    int enter_events;
    int leave_events;
};

int mm_find_out(MultiMonClient *c, struct wl_output *o) {
    for (int i = 0; i < c->out_count; i++) {
        if (c->outs[i].wl_out == o) {
            return i;
        }
    }
    return -1;
}

void mm_out_geom(void *data, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                 int32_t sub, const char *make, const char *model, int32_t tr) {
    (void)o;
    (void)pw;
    (void)ph;
    (void)sub;
    (void)make;
    (void)model;
    (void)tr;
    auto *oi = static_cast<MultiMonOutInfo *>(data);
    oi->geom_x = x;
    oi->geom_y = y;
}
void mm_out_mode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h,
                 int32_t refresh) {
    (void)o;
    (void)flags;
    auto *oi = static_cast<MultiMonOutInfo *>(data);
    oi->mode_w = w;
    oi->mode_h = h;
    oi->refresh_mhz = refresh;
}
void mm_out_done(void *data, struct wl_output *o) {
    (void)o;
    auto *oi = static_cast<MultiMonOutInfo *>(data);
    oi->done_count++;
}
void mm_out_scale(void *data, struct wl_output *o, int32_t factor) {
    (void)data;
    (void)o;
    (void)factor;
}
void mm_out_name(void *data, struct wl_output *o, const char *name) {
    (void)o;
    auto *oi = static_cast<MultiMonOutInfo *>(data);
    snprintf(oi->name, sizeof(oi->name), "%s", name ? name : "");
}
void mm_out_desc(void *data, struct wl_output *o, const char *desc) {
    (void)data;
    (void)o;
    (void)desc;
}
const struct wl_output_listener mm_out_listener = {
    mm_out_geom, mm_out_mode, mm_out_done, mm_out_scale, mm_out_name, mm_out_desc,
};

void mm_xout_pos(void *data, struct zxdg_output_v1 *xo, int32_t x, int32_t y) {
    (void)xo;
    auto *oi = static_cast<MultiMonOutInfo *>(data);
    oi->log_x = x;
    oi->log_y = y;
}
void mm_xout_size(void *data, struct zxdg_output_v1 *xo, int32_t w, int32_t h) {
    (void)xo;
    auto *oi = static_cast<MultiMonOutInfo *>(data);
    oi->log_w = w;
    oi->log_h = h;
}
void mm_xout_done(void *data, struct zxdg_output_v1 *xo) {
    (void)data;
    (void)xo;
}
void mm_xout_name(void *data, struct zxdg_output_v1 *xo, const char *name) {
    (void)xo;
    auto *oi = static_cast<MultiMonOutInfo *>(data);
    snprintf(oi->xdg_name, sizeof(oi->xdg_name), "%s", name ? name : "");
}
void mm_xout_desc(void *data, struct zxdg_output_v1 *xo, const char *desc) {
    (void)data;
    (void)xo;
    (void)desc;
}
const struct zxdg_output_v1_listener mm_xout_listener = {
    mm_xout_pos, mm_xout_size, mm_xout_done, mm_xout_name, mm_xout_desc,
};

void mm_surf_enter(void *data, struct wl_surface *s, struct wl_output *o) {
    (void)s;
    auto *c = static_cast<MultiMonClient *>(data);
    int idx = mm_find_out(c, o);
    if (idx >= 0) {
        c->entered_mask |= (1u << idx);
    }
    c->enter_events++;
}
void mm_surf_leave(void *data, struct wl_surface *s, struct wl_output *o) {
    (void)s;
    auto *c = static_cast<MultiMonClient *>(data);
    int idx = mm_find_out(c, o);
    if (idx >= 0) {
        c->entered_mask &= ~(1u << idx);
    }
    c->leave_events++;
}
const struct wl_surface_listener *get_mm_surf_listener() {
    static struct wl_surface_listener l;
    static bool ready = false;
    if (!ready) {
        memset(&l, 0, sizeof(l));
        l.enter = mm_surf_enter;
        l.leave = mm_surf_leave;
        ready = true;
    }
    return &l;
}

void mm_attach_xdg_outputs(MultiMonClient *c) {
    if (!c->out_mgr) {
        return;
    }
    for (int i = 0; i < c->out_count; i++) {
        if (c->outs[i].wl_out && !c->outs[i].xdg_out) {
            c->outs[i].xdg_out =
                zxdg_output_manager_v1_get_xdg_output(c->out_mgr, c->outs[i].wl_out);
            zxdg_output_v1_add_listener(c->outs[i].xdg_out, &mm_xout_listener, &c->outs[i]);
        }
    }
}

void mm_reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                   uint32_t ver) {
    auto *c = static_cast<MultiMonClient *>(data);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        c->compositor = static_cast<struct wl_compositor *>(
            wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4u ? ver : 4u));
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        c->shm = static_cast<struct wl_shm *>(wl_registry_bind(reg, name, &wl_shm_interface, 1u));
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        c->wm_base = static_cast<struct xdg_wm_base *>(
            wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 6u ? ver : 6u));
        xdg_wm_base_add_listener(c->wm_base, &xt_wm_listener, c);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        c->deco_mgr = static_cast<struct zxdg_decoration_manager_v1 *>(
            wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u));
    } else if (strcmp(iface, zxdg_output_manager_v1_interface.name) == 0) {
        c->out_mgr = static_cast<struct zxdg_output_manager_v1 *>(
            wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, ver < 3u ? ver : 3u));
        mm_attach_xdg_outputs(c);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && c->out_count < 4) {
        MultiMonOutInfo *oi = &c->outs[c->out_count++];
        memset(oi, 0, sizeof(*oi));
        oi->reg_name = name;
        oi->wl_out = static_cast<struct wl_output *>(
            wl_registry_bind(reg, name, &wl_output_interface, ver < 4u ? ver : 4u));
        wl_output_add_listener(oi->wl_out, &mm_out_listener, oi);
        mm_attach_xdg_outputs(c);
    }
}
void mm_reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}
const struct wl_registry_listener mm_reg_listener = {mm_reg_global, mm_reg_remove};

void mm_commit_buf(MultiMonClient *c, int32_t w, int32_t h) {
    if (c->buf) wl_buffer_destroy(c->buf);
    if (c->pool) wl_shm_pool_destroy(c->pool);
    if (c->shm_map && c->shm_map != MAP_FAILED) munmap(c->shm_map, c->shm_size);
    if (c->shm_fd >= 0) close(c->shm_fd);
    c->shm_size = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    c->shm_fd = memfd_create("mm-win", MFD_CLOEXEC);
    assert(c->shm_fd >= 0 && ftruncate(c->shm_fd, static_cast<off_t>(c->shm_size)) == 0);
    c->shm_map = mmap(nullptr, c->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, c->shm_fd, 0);
    assert(c->shm_map != MAP_FAILED);
    auto *px = static_cast<uint32_t *>(c->shm_map);
    for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); i++) {
        px[i] = 0xff2890c8u;
    }
    c->pool = wl_shm_create_pool(c->shm, c->shm_fd, static_cast<int32_t>(c->shm_size));
    c->buf = wl_shm_pool_create_buffer(c->pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
    c->cur_w = w;
    c->cur_h = h;
    wl_surface_attach(c->surface, c->buf, 0, 0);
    wl_surface_damage_buffer(c->surface, 0, 0, w, h);
    wl_surface_commit(c->surface);
}

void mm_xdg_surf_cfg(void *data, struct xdg_surface *xs, uint32_t serial) {
    auto *c = static_cast<MultiMonClient *>(data);
    xdg_surface_ack_configure(xs, serial);
    c->configured++;
    int32_t w = c->cfg_w > 0 ? c->cfg_w : (c->cur_w > 0 ? c->cur_w : 200);
    int32_t h = c->cfg_h > 0 ? c->cfg_h : (c->cur_h > 0 ? c->cur_h : 120);
    if (w != c->cur_w || h != c->cur_h) {
        mm_commit_buf(c, w, h);
    }
}
const struct xdg_surface_listener mm_xdg_surf_listener = {mm_xdg_surf_cfg};

void mm_xdg_tl_cfg(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h,
                   struct wl_array *states) {
    (void)tl;
    (void)states;
    auto *c = static_cast<MultiMonClient *>(data);
    c->cfg_w = w;
    c->cfg_h = h;
}
void mm_xdg_tl_close(void *data, struct xdg_toplevel *tl) {
    (void)data;
    (void)tl;
}
void mm_xdg_tl_bounds(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h) {
    (void)data;
    (void)tl;
    (void)w;
    (void)h;
}
void mm_xdg_tl_caps(void *data, struct xdg_toplevel *tl, struct wl_array *caps) {
    (void)data;
    (void)tl;
    (void)caps;
}
const struct xdg_toplevel_listener *get_mm_tl_listener() {
    static struct xdg_toplevel_listener l;
    static bool ready = false;
    if (!ready) {
        memset(&l, 0, sizeof(l));
        l.configure = mm_xdg_tl_cfg;
        l.close = mm_xdg_tl_close;
        l.configure_bounds = mm_xdg_tl_bounds;
        l.wm_capabilities = mm_xdg_tl_caps;
        ready = true;
    }
    return &l;
}

char read_token(int fd) {
    char tok = 0;
    return read(fd, &tok, 1) == 1 ? tok : 0;
}

void test_output_mode_spec_parser() {
    comp::OutputModeSpec sp{};
    assert(comp::parse_output_mode_spec("HDMI-A-1:1920x1080@60+1280+0", &sp));
    assert(strcmp(sp.name, "HDMI-A-1") == 0);
    assert(strcmp(sp.mode_str, "1920x1080@60") == 0);
    assert(sp.has_pos && sp.x == 1280 && sp.y == 0);

    assert(comp::parse_output_mode_spec("DP-1:2560x1440@144", &sp));
    assert(strcmp(sp.name, "DP-1") == 0);
    assert(strcmp(sp.mode_str, "2560x1440@144") == 0);
    assert(!sp.has_pos);

    assert(comp::parse_output_mode_spec("Virtual-2:+800+0", &sp));
    assert(strcmp(sp.name, "Virtual-2") == 0);
    assert(sp.mode_str[0] == '\0');
    assert(sp.has_pos && sp.x == 800 && sp.y == 0);

    assert(comp::parse_output_mode_spec("Virtual-1:-640+120", &sp));
    assert(strcmp(sp.name, "Virtual-1") == 0);
    assert(sp.has_pos && sp.x == -640 && sp.y == 120);

    assert(comp::parse_output_mode_spec("800x600@75", &sp));
    assert(sp.name[0] == '\0');
    assert(strcmp(sp.mode_str, "800x600@75") == 0);
    assert(!sp.has_pos);

    assert(!comp::parse_output_mode_spec("", &sp));
    assert(!comp::parse_output_mode_spec(":800x600", &sp));
    assert(!comp::parse_output_mode_spec("HDMI-1:", &sp));
    assert(!comp::parse_output_mode_spec("HDMI-1:badmode", &sp));
    assert(!comp::parse_output_mode_spec("HDMI-1:+800", &sp));
}

void test_multi_monitor_arrangement_modes_and_routing() {
    char tmp_dir[] = "/tmp/brisa-comp-mm-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput out1;
    comp::HeadlessOutput out2;
    assert(out1.init(640, 480, 60, "OUT-1"));
    assert(out2.init(800, 600, 144, "OUT-2"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-mm";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(out1.output(), cfg, 0, 0));
    uint32_t id1 = compositor.output_layout(0).id;
    assert(id1 != 0);
    uint32_t id2 = compositor.add_output(out2.output(), 640, 0);
    assert(id2 != 0 && id2 != id1);
    assert(compositor.output_count() == 2);

    comp::OutputLayoutInfo lay0 = compositor.output_layout(0);
    comp::OutputLayoutInfo lay1 = compositor.output_layout(1);
    assert(lay0.x == 0 && lay0.y == 0 && lay0.width == 640 && lay0.height == 480 &&
           lay0.refresh_hz == 60 && strcmp(lay0.name, "OUT-1") == 0);
    assert(lay1.x == 640 && lay1.y == 0 && lay1.width == 800 && lay1.height == 600 &&
           lay1.refresh_hz == 144 && strcmp(lay1.name, "OUT-2") == 0);
    assert(compositor.step(0) == 0);

    /* Pointer starts centered on OUT-1 (320, 240); cross seam to OUT-2 and test L-shape clamp. */
    assert(compositor.cursor_output_id() == id1);
    auto send_rel = [&](int32_t dx, int32_t dy) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_MOTION;
        e.dx = dx;
        e.dy = dy;
        compositor.feed_input_event(e);
    };
    send_rel(340, 0); /* 320 + 340 = 660 -> inside OUT-2 [640..1440) */
    assert(compositor.pointer_x() == 660 && compositor.pointer_y() == 240);
    assert(compositor.cursor_output_id() == id2);
    assert(compositor.step(0) == 0);

    /* Move down into OUT-2's lower extension (680, 540), then push left into empty L-notch. */
    send_rel(20, 300);
    assert(compositor.pointer_x() == 680 && compositor.pointer_y() == 540);
    send_rel(-80, 0); /* (600, 540) is outside both -> closest point is (640, 540) on OUT-2! */
    assert(compositor.pointer_x() == 640 && compositor.pointer_y() == 540);
    assert(compositor.cursor_output_id() == id2);

    /* Move back to OUT-1 and clamp at its bottom edge (300, 479). */
    send_rel(-340, -100);
    assert(compositor.pointer_x() == 300 && compositor.pointer_y() == 440);
    assert(compositor.cursor_output_id() == id1);
    send_rel(0, 80);
    assert(compositor.pointer_x() == 300 && compositor.pointer_y() == 479);

    int p2c[2];
    int c2p[2];
    assert(pipe(p2c) == 0 && pipe(c2p) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(p2c[1]);
        close(c2p[0]);
        struct wl_display *dpy = wl_display_connect("wayland-mm");
        if (!dpy) _exit(10);

        MultiMonClient c{};
        c.shm_fd = -1;
        c.shm_map = MAP_FAILED;
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &mm_reg_listener, &c);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);

        if (!c.compositor || !c.shm || !c.wm_base || !c.deco_mgr || !c.out_mgr || c.out_count != 2)
            _exit(11);
        /* Verify both wl_output and zxdg_output_v1 reported exact per-monitor modes & layout. */
        if (c.outs[0].mode_w != 640 || c.outs[0].mode_h != 480 || c.outs[0].refresh_mhz != 60000 ||
            c.outs[0].log_x != 0 || c.outs[0].log_y != 0 || c.outs[0].log_w != 640 ||
            c.outs[0].log_h != 480 || strcmp(c.outs[0].xdg_name, "OUT-1") != 0) {
            _exit(12);
        }
        if (c.outs[1].mode_w != 800 || c.outs[1].mode_h != 600 ||
            c.outs[1].refresh_mhz != 144000 || c.outs[1].log_x != 640 || c.outs[1].log_y != 0 ||
            c.outs[1].log_w != 800 || c.outs[1].log_h != 600 ||
            strcmp(c.outs[1].xdg_name, "OUT-2") != 0) {
            _exit(13);
        }

        c.surface = wl_compositor_create_surface(c.compositor);
        wl_surface_add_listener(c.surface, get_mm_surf_listener(), &c);
        c.xdg_surface = xdg_wm_base_get_xdg_surface(c.wm_base, c.surface);
        xdg_surface_add_listener(c.xdg_surface, &mm_xdg_surf_listener, &c);
        c.toplevel = xdg_surface_get_toplevel(c.xdg_surface);
        xdg_toplevel_add_listener(c.toplevel, get_mm_tl_listener(), &c);
        c.deco = zxdg_decoration_manager_v1_get_toplevel_decoration(c.deco_mgr, c.toplevel);
        wl_surface_commit(c.surface);
        while (c.cur_w == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(14);
        }
        wl_display_roundtrip(dpy);
        if (c.entered_mask != 0x1u) _exit(15); /* initially only on OUT-1 */
        if (!send_token(c2p[1], '1')) _exit(16);

        /* Wait for step A: window moved to span both monitors -> entered_mask == 0x3. */
        if (read_token(p2c[0]) != 'A') _exit(17);
        wl_display_roundtrip(dpy);
        if (c.entered_mask != 0x3u) _exit(18);
        if (!send_token(c2p[1], '2')) _exit(19);

        /* Wait for step B: moved exclusively onto OUT-2 -> entered_mask == 0x2. */
        if (read_token(p2c[0]) != 'B') _exit(20);
        wl_display_roundtrip(dpy);
        if (c.entered_mask != 0x2u) _exit(21);
        if (!send_token(c2p[1], '3')) _exit(22);

        /* Wait for step C: maximized on OUT-2 -> must receive 800 x (600 - 32). */
        if (read_token(p2c[0]) != 'C') _exit(23);
        wl_display_roundtrip(dpy);
        if (c.cfg_w != 800 || c.cfg_h != 600 - comp::SSD_TITLEBAR_HEIGHT) _exit(24);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '4')) _exit(25);

        /* Step D: request explicit fullscreen on OUT-1 (wl_output 0), then unfullscreen. */
        if (read_token(p2c[0]) != 'D') _exit(26);
        xdg_toplevel_unset_maximized(c.toplevel);
        wl_display_roundtrip(dpy);
        xdg_toplevel_set_fullscreen(c.toplevel, c.outs[0].wl_out);
        wl_display_roundtrip(dpy);
        if (c.cfg_w != 640 || c.cfg_h != 480) _exit(27);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '5')) _exit(28);

        /* Step E: unfullscreen, then check live rearrangement + per-monitor mode change. */
        if (read_token(p2c[0]) != 'E') _exit(29);
        xdg_toplevel_unset_fullscreen(c.toplevel);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '6')) _exit(30);

        if (read_token(p2c[0]) != 'F') _exit(31);
        wl_display_roundtrip(dpy);
        if (c.outs[1].log_x != 0 || c.outs[1].log_y != 480 || c.outs[1].mode_w != 1024 ||
            c.outs[1].mode_h != 768 || c.outs[1].refresh_mhz != 75000 ||
            c.outs[1].log_w != 1024 || c.outs[1].log_h != 768) {
            _exit(32);
        }
        /* OUT-1 must remain unaffected at 640x480@60. */
        if (c.outs[0].mode_w != 640 || c.outs[0].mode_h != 480 || c.outs[0].refresh_mhz != 60000) {
            _exit(33);
        }
        if (!send_token(c2p[1], '7')) _exit(34);

        /* Step G: OUT-2 removed -> window relocated onto OUT-1, entered_mask == 0x1. */
        if (read_token(p2c[0]) != 'G') _exit(35);
        wl_display_roundtrip(dpy);
        if (c.entered_mask != 0x1u) _exit(36);
        if (!send_token(c2p[1], '8')) _exit(37);

        if (c.buf) wl_buffer_destroy(c.buf);
        if (c.pool) wl_shm_pool_destroy(c.pool);
        if (c.shm_map && c.shm_map != MAP_FAILED) munmap(c.shm_map, c.shm_size);
        if (c.shm_fd >= 0) close(c.shm_fd);
        zxdg_toplevel_decoration_v1_destroy(c.deco);
        xdg_toplevel_destroy(c.toplevel);
        xdg_surface_destroy(c.xdg_surface);
        wl_surface_destroy(c.surface);
        for (int i = 0; i < c.out_count; i++) {
            if (c.outs[i].xdg_out) zxdg_output_v1_destroy(c.outs[i].xdg_out);
            if (c.outs[i].wl_out) wl_output_release(c.outs[i].wl_out);
        }
        zxdg_output_manager_v1_destroy(c.out_mgr);
        zxdg_decoration_manager_v1_destroy(c.deco_mgr);
        xdg_wm_base_destroy(c.wm_base);
        wl_shm_destroy(c.shm);
        wl_compositor_destroy(c.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }
    close(p2c[0]);
    close(c2p[1]);

    assert(pump_until_token(compositor, c2p[0]) == '1');
    uint32_t sid = compositor.mapped_surface_id_at(0);
    assert(sid != 0);

    /* Step A: move window to (560, 100) spanning seam x=640 across OUT-1 and OUT-2. */
    assert(compositor.move_surface_by_id(sid, 560, 100));
    assert(compositor.step(0) == 0);
    assert(pixel_at(out1, 580, 140) == 0xff2890c8u); /* left slice on OUT-1 */
    assert(pixel_at(out2, 60, 140) == 0xff2890c8u);  /* right slice at 700 - 640 = 60 on OUT-2 */
    assert(pixel_at(out2, 10, 100 - comp::SSD_TITLEBAR_HEIGHT - 1) ==
           gfx::Color::rgb(96, 165, 250).to_argb()); /* SSD top border continues onto OUT-2 */
    assert(send_token(p2c[1], 'A'));
    assert(pump_until_token(compositor, c2p[0]) == '2');

    /* Step B: move window completely onto OUT-2 at (720, 120) -> OUT-1 cleared, OUT-2 painted. */
    assert(compositor.move_surface_by_id(sid, 720, 120));
    assert(compositor.step(0) == 0);
    assert(pixel_at(out1, 580, 140) == gfx::Color::rgb(18, 28, 46).to_argb());
    assert(pixel_at(out2, 100, 150) == 0xff2890c8u);
    assert(send_token(p2c[1], 'B'));
    assert(pump_until_token(compositor, c2p[0]) == '3');

    /* Step C: maximize on OUT-2 -> fills (640, 32, 800, 568). */
    assert(compositor.maximize_surface_by_id(sid));
    assert(send_token(p2c[1], 'C'));
    assert(pump_until_token(compositor, c2p[0]) == '4');
    gfx::Rect g = compositor.surface_geometry_by_id(sid);
    assert(g.x == 640 && g.y == comp::SSD_TITLEBAR_HEIGHT && g.w == 800 &&
           g.h == 600 - comp::SSD_TITLEBAR_HEIGHT);

    /* Step D: explicit fullscreen on OUT-1 (0, 0, 640, 480). */
    assert(send_token(p2c[1], 'D'));
    assert(pump_until_token(compositor, c2p[0]) == '5');
    g = compositor.surface_geometry_by_id(sid);
    assert(g.x == 0 && g.y == 0 && g.w == 640 && g.h == 480);

    /* Step E: unfullscreen back to OUT-2, then rearrange vertically & resize OUT-2 to 1024x768@75. */
    assert(send_token(p2c[1], 'E'));
    assert(pump_until_token(compositor, c2p[0]) == '6');

    assert(compositor.set_output_position(id2, 0, 480));
    assert(out2.resize(1024, 768, 75));
    compositor.notify_output_changed(id2);
    assert(compositor.step(0) == 0);
    /* Pointer can now cross vertically from OUT-1 bottom (300, 479) into OUT-2 (300, 509)! */
    send_rel(0, 30);
    assert(compositor.pointer_x() == 300 && compositor.pointer_y() == 509);
    assert(compositor.cursor_output_id() == id2);
    assert(send_token(p2c[1], 'F'));
    assert(pump_until_token(compositor, c2p[0]) == '7');

    /* Step G: park window exclusively on OUT-2, then remove OUT-2 -> pointer & window recover! */
    assert(compositor.move_surface_by_id(sid, 100, 600));
    assert(compositor.step(0) == 0);
    assert(compositor.remove_output(id2));
    assert(compositor.output_count() == 1);
    assert(compositor.cursor_output_id() == id1);
    assert(compositor.pointer_y() == 479);
    g = compositor.surface_geometry_by_id(sid);
    assert(g.x < 640 && g.y < 480); /* relocated onto OUT-1 */
    assert(send_token(p2c[1], 'G'));
    assert(pump_until_token(compositor, c2p[0]) == '8');

    close(p2c[1]);
    close(c2p[0]);
    assert(pump_until_exit(compositor, pid) == 0);

    compositor.destroy();
    rmdir(tmp_dir);
}

struct HiDpiOutInfo {
    struct wl_output *wl_out;
    struct zxdg_output_v1 *xdg_out;
    int32_t mode_w;
    int32_t mode_h;
    int32_t int_scale;
    int32_t log_x;
    int32_t log_y;
    int32_t log_w;
    int32_t log_h;
    char name[32];
};

struct HiDpiClient {
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct zxdg_output_manager_v1 *out_mgr;
    struct wp_viewporter *viewporter;
    struct wp_fractional_scale_manager_v1 *frac_mgr;
    HiDpiOutInfo outs[4];
    int out_count;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct zxdg_toplevel_decoration_v1 *deco;
    struct wp_viewport *viewport;
    struct wp_fractional_scale_v1 *frac_scale;
    uint32_t preferred_scale_120;
    int32_t cfg_w;
    int32_t cfg_h;
    int configured;
    struct wl_buffer *buf;
    struct wl_shm_pool *pool;
    int shm_fd;
    void *shm_map;
    size_t shm_size;
};

void hd_out_geom(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                 int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)d;
    (void)o;
    (void)x;
    (void)y;
    (void)pw;
    (void)ph;
    (void)sub;
    (void)mk;
    (void)md;
    (void)tr;
}
void hd_out_mode(void *d, struct wl_output *o, uint32_t fl, int32_t w, int32_t h, int32_t r) {
    (void)o;
    (void)fl;
    (void)r;
    auto *oi = static_cast<HiDpiOutInfo *>(d);
    oi->mode_w = w;
    oi->mode_h = h;
}
void hd_out_done(void *d, struct wl_output *o) {
    (void)d;
    (void)o;
}
void hd_out_scale(void *d, struct wl_output *o, int32_t factor) {
    (void)o;
    static_cast<HiDpiOutInfo *>(d)->int_scale = factor;
}
void hd_out_name(void *d, struct wl_output *o, const char *name) {
    (void)o;
    auto *oi = static_cast<HiDpiOutInfo *>(d);
    snprintf(oi->name, sizeof(oi->name), "%s", name ? name : "");
}
void hd_out_desc(void *d, struct wl_output *o, const char *desc) {
    (void)d;
    (void)o;
    (void)desc;
}
const struct wl_output_listener hd_out_listener = {
    hd_out_geom, hd_out_mode, hd_out_done, hd_out_scale, hd_out_name, hd_out_desc,
};

void hd_xout_pos(void *d, struct zxdg_output_v1 *xo, int32_t x, int32_t y) {
    (void)xo;
    auto *oi = static_cast<HiDpiOutInfo *>(d);
    oi->log_x = x;
    oi->log_y = y;
}
void hd_xout_size(void *d, struct zxdg_output_v1 *xo, int32_t w, int32_t h) {
    (void)xo;
    auto *oi = static_cast<HiDpiOutInfo *>(d);
    oi->log_w = w;
    oi->log_h = h;
}
void hd_xout_done(void *d, struct zxdg_output_v1 *xo) {
    (void)d;
    (void)xo;
}
void hd_xout_name(void *d, struct zxdg_output_v1 *xo, const char *n) {
    (void)d;
    (void)xo;
    (void)n;
}
void hd_xout_desc(void *d, struct zxdg_output_v1 *xo, const char *desc) {
    (void)d;
    (void)xo;
    (void)desc;
}
const struct zxdg_output_v1_listener hd_xout_listener = {
    hd_xout_pos, hd_xout_size, hd_xout_done, hd_xout_name, hd_xout_desc,
};

void hd_frac_pref(void *d, struct wp_fractional_scale_v1 *fs, uint32_t scale) {
    (void)fs;
    static_cast<HiDpiClient *>(d)->preferred_scale_120 = scale;
}
const struct wp_fractional_scale_v1_listener hd_frac_listener = {hd_frac_pref};

void hd_attach_xdg_outputs(HiDpiClient *c) {
    if (!c->out_mgr) return;
    for (int i = 0; i < c->out_count; i++) {
        if (c->outs[i].wl_out && !c->outs[i].xdg_out) {
            c->outs[i].xdg_out =
                zxdg_output_manager_v1_get_xdg_output(c->out_mgr, c->outs[i].wl_out);
            zxdg_output_v1_add_listener(c->outs[i].xdg_out, &hd_xout_listener, &c->outs[i]);
        }
    }
}

void hd_reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface,
                   uint32_t ver) {
    auto *c = static_cast<HiDpiClient *>(d);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        c->compositor = static_cast<struct wl_compositor *>(
            wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4u ? ver : 4u));
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        c->shm = static_cast<struct wl_shm *>(wl_registry_bind(reg, name, &wl_shm_interface, 1u));
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        c->wm_base = static_cast<struct xdg_wm_base *>(
            wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 6u ? ver : 6u));
        xdg_wm_base_add_listener(c->wm_base, &xt_wm_listener, c);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        c->deco_mgr = static_cast<struct zxdg_decoration_manager_v1 *>(
            wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u));
    } else if (strcmp(iface, zxdg_output_manager_v1_interface.name) == 0) {
        c->out_mgr = static_cast<struct zxdg_output_manager_v1 *>(
            wl_registry_bind(reg, name, &zxdg_output_manager_v1_interface, ver < 3u ? ver : 3u));
        hd_attach_xdg_outputs(c);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        c->viewporter = static_cast<struct wp_viewporter *>(
            wl_registry_bind(reg, name, &wp_viewporter_interface, 1u));
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        c->frac_mgr = static_cast<struct wp_fractional_scale_manager_v1 *>(
            wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1u));
    } else if (strcmp(iface, wl_output_interface.name) == 0 && c->out_count < 4) {
        HiDpiOutInfo *oi = &c->outs[c->out_count++];
        memset(oi, 0, sizeof(*oi));
        oi->wl_out = static_cast<struct wl_output *>(
            wl_registry_bind(reg, name, &wl_output_interface, ver < 4u ? ver : 4u));
        wl_output_add_listener(oi->wl_out, &hd_out_listener, oi);
        hd_attach_xdg_outputs(c);
    }
}
void hd_reg_remove(void *d, struct wl_registry *reg, uint32_t name) {
    (void)d;
    (void)reg;
    (void)name;
}
const struct wl_registry_listener hd_reg_listener = {hd_reg_global, hd_reg_remove};

void hd_xdg_surf_cfg(void *d, struct xdg_surface *xs, uint32_t serial) {
    auto *c = static_cast<HiDpiClient *>(d);
    xdg_surface_ack_configure(xs, serial);
    c->configured++;
}
const struct xdg_surface_listener hd_xdg_surf_listener = {hd_xdg_surf_cfg};

void hd_xdg_tl_cfg(void *d, struct xdg_toplevel *tl, int32_t w, int32_t h,
                   struct wl_array *states) {
    (void)tl;
    (void)states;
    auto *c = static_cast<HiDpiClient *>(d);
    c->cfg_w = w;
    c->cfg_h = h;
}
const struct xdg_toplevel_listener *get_hd_tl_listener() {
    static struct xdg_toplevel_listener l;
    static bool ready = false;
    if (!ready) {
        memset(&l, 0, sizeof(l));
        l.configure = hd_xdg_tl_cfg;
        l.close = mm_xdg_tl_close;
        l.configure_bounds = mm_xdg_tl_bounds;
        l.wm_capabilities = mm_xdg_tl_caps;
        ready = true;
    }
    return &l;
}

void hd_commit_split_buf(HiDpiClient *c, int32_t bw, int32_t bh, uint32_t left_col,
                         uint32_t right_col) {
    if (c->buf) wl_buffer_destroy(c->buf);
    if (c->pool) wl_shm_pool_destroy(c->pool);
    if (c->shm_map && c->shm_map != MAP_FAILED) munmap(c->shm_map, c->shm_size);
    if (c->shm_fd >= 0) close(c->shm_fd);
    c->shm_size = static_cast<size_t>(bw) * static_cast<size_t>(bh) * 4u;
    c->shm_fd = memfd_create("hd-win", MFD_CLOEXEC);
    assert(c->shm_fd >= 0 && ftruncate(c->shm_fd, static_cast<off_t>(c->shm_size)) == 0);
    c->shm_map = mmap(nullptr, c->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, c->shm_fd, 0);
    assert(c->shm_map != MAP_FAILED);
    auto *px = static_cast<uint32_t *>(c->shm_map);
    for (int32_t y = 0; y < bh; y++) {
        for (int32_t x = 0; x < bw; x++) {
            px[y * bw + x] = (x < bw / 2) ? left_col : right_col;
        }
    }
    c->pool = wl_shm_create_pool(c->shm, c->shm_fd, static_cast<int32_t>(c->shm_size));
    c->buf = wl_shm_pool_create_buffer(c->pool, 0, bw, bh, bw * 4, WL_SHM_FORMAT_XRGB8888);
    wl_surface_attach(c->surface, c->buf, 0, 0);
    wl_surface_damage_buffer(c->surface, 0, 0, bw, bh);
    wl_surface_commit(c->surface);
}

void test_hidpi_scale_parser() {
    uint32_t s = 0;
    assert(comp::parse_scale_120("1", &s) && s == comp::SCALE_100);
    assert(comp::parse_scale_120("1.0", &s) && s == comp::SCALE_100);
    assert(comp::parse_scale_120("100%", &s) && s == comp::SCALE_100);
    assert(comp::parse_scale_120("1.25", &s) && s == comp::SCALE_125);
    assert(comp::parse_scale_120("125%", &s) && s == comp::SCALE_125);
    assert(comp::parse_scale_120("1.5", &s) && s == comp::SCALE_150);
    assert(comp::parse_scale_120("150%", &s) && s == comp::SCALE_150);
    assert(comp::parse_scale_120("2", &s) && s == comp::SCALE_200);
    assert(comp::parse_scale_120("2.0", &s) && s == comp::SCALE_200);
    assert(comp::parse_scale_120("200%", &s) && s == comp::SCALE_200);

    comp::OutputModeSpec sp{};
    assert(comp::parse_output_scale_spec("HDMI-A-1:150%", &sp));
    assert(strcmp(sp.name, "HDMI-A-1") == 0 && sp.scale_120 == comp::SCALE_150);
    assert(comp::parse_output_scale_spec("1.25", &sp));
    assert(sp.name[0] == '\0' && sp.scale_120 == comp::SCALE_125);

    assert(!comp::parse_scale_120("0.5", &s));
    assert(!comp::parse_scale_120("50%", &s));
    assert(!comp::parse_scale_120("500%", &s));
    assert(!comp::parse_scale_120("abc", &s));
    assert(!comp::parse_scale_120("", &s));
}

void test_hidpi_per_monitor_scaling_fractional_and_viewporter() {
    char tmp_dir[] = "/tmp/brisa-comp-hd-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    /* Four monitors simultaneously at 100%, 125%, 150%, and 200% scale factors. */
    comp::HeadlessOutput out100;
    comp::HeadlessOutput out125;
    comp::HeadlessOutput out150;
    comp::HeadlessOutput out200;
    assert(out100.init(640, 480, 60, "MON-100"));  /* logical 640x480 @ 100% */
    assert(out125.init(1000, 600, 60, "MON-125")); /* logical 800x480 @ 125% */
    assert(out150.init(1200, 720, 60, "MON-150")); /* logical 800x480 @ 150% */
    assert(out200.init(1280, 960, 60, "MON-200")); /* logical 640x480 @ 200% */

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-hd";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(out100.output(), cfg, 0, 0, comp::SCALE_100));
    uint32_t id125 = compositor.add_output(out125.output(), 640, 0, comp::SCALE_125);
    uint32_t id150 = compositor.add_output(out150.output(), 1440, 0, comp::SCALE_150);
    uint32_t id200 = compositor.add_output(out200.output(), 2240, 0, comp::SCALE_200);
    assert(id125 != 0 && id150 != 0 && id200 != 0);
    assert(compositor.output_count() == 4);

    assert(compositor.output_layout(0).width == 640 && compositor.output_layout(0).height == 480 &&
           compositor.output_layout(0).scale_120 == comp::SCALE_100);
    assert(compositor.output_layout(1).width == 800 && compositor.output_layout(1).height == 480 &&
           compositor.output_layout(1).scale_120 == comp::SCALE_125);
    assert(compositor.output_layout(2).width == 800 && compositor.output_layout(2).height == 480 &&
           compositor.output_layout(2).scale_120 == comp::SCALE_150);
    assert(compositor.output_layout(3).width == 640 && compositor.output_layout(3).height == 480 &&
           compositor.output_layout(3).scale_120 == comp::SCALE_200);
    assert(compositor.step(0) == 0);

    int p2c[2];
    int c2p[2];
    assert(pipe(p2c) == 0 && pipe(c2p) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(p2c[1]);
        close(c2p[0]);
        struct wl_display *dpy = wl_display_connect("wayland-hd");
        if (!dpy) _exit(10);

        HiDpiClient c{};
        c.shm_fd = -1;
        c.shm_map = MAP_FAILED;
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &hd_reg_listener, &c);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);

        if (!c.compositor || !c.shm || !c.wm_base || !c.deco_mgr || !c.out_mgr || !c.viewporter ||
            !c.frac_mgr || c.out_count != 4) {
            _exit(11);
        }
        /* Verify physical wl_output.mode, integer wl_output.scale, and logical zxdg_output size. */
        if (c.outs[0].mode_w != 640 || c.outs[0].int_scale != 1 || c.outs[0].log_w != 640 ||
            c.outs[0].log_h != 480)
            _exit(12);
        if (c.outs[1].mode_w != 1000 || c.outs[1].int_scale != 2 || c.outs[1].log_w != 800 ||
            c.outs[1].log_h != 480)
            _exit(13);
        if (c.outs[2].mode_w != 1200 || c.outs[2].int_scale != 2 || c.outs[2].log_w != 800 ||
            c.outs[2].log_h != 480)
            _exit(14);
        if (c.outs[3].mode_w != 1280 || c.outs[3].int_scale != 2 || c.outs[3].log_w != 640 ||
            c.outs[3].log_h != 480)
            _exit(15);

        c.surface = wl_compositor_create_surface(c.compositor);
        c.xdg_surface = xdg_wm_base_get_xdg_surface(c.wm_base, c.surface);
        xdg_surface_add_listener(c.xdg_surface, &hd_xdg_surf_listener, &c);
        c.toplevel = xdg_surface_get_toplevel(c.xdg_surface);
        xdg_toplevel_add_listener(c.toplevel, get_hd_tl_listener(), &c);
        xdg_toplevel_set_title(c.toplevel, "HiDPI");
        c.deco = zxdg_decoration_manager_v1_get_toplevel_decoration(c.deco_mgr, c.toplevel);
        c.viewport = wp_viewporter_get_viewport(c.viewporter, c.surface);
        c.frac_scale =
            wp_fractional_scale_manager_v1_get_fractional_scale(c.frac_mgr, c.surface);
        wp_fractional_scale_v1_add_listener(c.frac_scale, &hd_frac_listener, &c);
        wl_surface_commit(c.surface);
        wl_display_roundtrip(dpy);
        if (c.preferred_scale_120 != comp::SCALE_100) _exit(16);

        /* Commit 1x buffer (160x100) on MON-100. */
        wp_viewport_set_destination(c.viewport, 160, 100);
        hd_commit_split_buf(&c, 160, 100, 0xffe03030u, 0xff30c040u);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '1')) _exit(17);

        /* Step A: moved to MON-125 -> preferred_scale == 150 -> commit native 200x125 buffer. */
        if (read_token(p2c[0]) != 'A') _exit(18);
        wl_display_roundtrip(dpy);
        if (c.preferred_scale_120 != comp::SCALE_125) _exit(19);
        wp_viewport_set_destination(c.viewport, 160, 100);
        hd_commit_split_buf(&c, 200, 125, 0xffe03030u, 0xff30c040u);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '2')) _exit(20);

        /* Step B: moved to MON-150 -> preferred_scale == 180 -> commit native 240x150 buffer. */
        if (read_token(p2c[0]) != 'B') _exit(21);
        wl_display_roundtrip(dpy);
        if (c.preferred_scale_120 != comp::SCALE_150) _exit(22);
        wp_viewport_set_destination(c.viewport, 160, 100);
        hd_commit_split_buf(&c, 240, 150, 0xffe03030u, 0xff30c040u);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '3')) _exit(23);

        /* Step C: moved to MON-200 -> preferred_scale == 240 -> unset viewport, use buffer_scale=2. */
        if (read_token(p2c[0]) != 'C') _exit(24);
        wl_display_roundtrip(dpy);
        if (c.preferred_scale_120 != comp::SCALE_200) _exit(25);
        wp_viewport_set_destination(c.viewport, -1, -1);
        wl_surface_set_buffer_scale(c.surface, 2);
        hd_commit_split_buf(&c, 320, 200, 0xffe03030u, 0xff30c040u);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '4')) _exit(26);

        /* Step D: maximize on MON-200 -> receives logical 640x(480-32), not physical 1280x960. */
        if (read_token(p2c[0]) != 'D') _exit(27);
        wl_display_roundtrip(dpy);
        if (c.cfg_w != 640 || c.cfg_h != 480 - comp::SSD_TITLEBAR_HEIGHT) _exit(28);
        if (!send_token(c2p[1], '5')) _exit(29);

        /* Step E: live scale change on MON-200 from 200% -> 150% updates preferred_scale & xdg_out. */
        if (read_token(p2c[0]) != 'E') _exit(30);
        wl_display_roundtrip(dpy);
        if (c.preferred_scale_120 != comp::SCALE_150 || c.outs[3].log_w != 853 ||
            c.outs[3].log_h != 640) {
            _exit(31);
        }
        if (!send_token(c2p[1], '6')) _exit(32);

        if (c.buf) wl_buffer_destroy(c.buf);
        if (c.pool) wl_shm_pool_destroy(c.pool);
        if (c.shm_map && c.shm_map != MAP_FAILED) munmap(c.shm_map, c.shm_size);
        if (c.shm_fd >= 0) close(c.shm_fd);
        wp_fractional_scale_v1_destroy(c.frac_scale);
        wp_viewport_destroy(c.viewport);
        zxdg_toplevel_decoration_v1_destroy(c.deco);
        xdg_toplevel_destroy(c.toplevel);
        xdg_surface_destroy(c.xdg_surface);
        wl_surface_destroy(c.surface);
        for (int i = 0; i < c.out_count; i++) {
            if (c.outs[i].xdg_out) zxdg_output_v1_destroy(c.outs[i].xdg_out);
            if (c.outs[i].wl_out) wl_output_release(c.outs[i].wl_out);
        }
        wp_fractional_scale_manager_v1_destroy(c.frac_mgr);
        wp_viewporter_destroy(c.viewporter);
        zxdg_output_manager_v1_destroy(c.out_mgr);
        zxdg_decoration_manager_v1_destroy(c.deco_mgr);
        xdg_wm_base_destroy(c.wm_base);
        wl_shm_destroy(c.shm);
        wl_compositor_destroy(c.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }
    close(p2c[0]);
    close(c2p[1]);

    assert(pump_until_token(compositor, c2p[0]) == '1');
    uint32_t sid = compositor.mapped_surface_id_at(0);
    assert(sid != 0);
    gfx::Rect g = compositor.surface_geometry_by_id(sid);
    assert(g.w == 160 && g.h == 100);

    /* Step A: move onto MON-125 at logical (700, 100) -> local (60, 100) -> phys (75, 125), 200x125. */
    assert(compositor.move_surface_by_id(sid, 700, 100));
    assert(send_token(p2c[1], 'A'));
    assert(pump_until_token(compositor, c2p[0]) == '2');
    assert(compositor.step(0) == 0);
    g = compositor.surface_geometry_by_id(sid);
    assert(g.w == 160 && g.h == 100); /* logical size preserved at 125% */
    /* Native 1:1 split at physical x = 75 + 100 = 175: pixel 174 is red, 175 is green! */
    assert(pixel_at(out125, 174, 150) == 0xffe03030u);
    assert(pixel_at(out125, 175, 150) == 0xff30c040u);
    /* SSD titlebar scaled 1.25x: 32 * 1.25 = 40 physical px above y=125 -> [85..125). */
    assert(pixel_at(out125, 80, 90) == gfx::Color::rgb(32, 38, 52).to_argb());

    /* Step B: move onto MON-150 at logical (1500, 100) -> local (60, 100) -> phys (90, 150), 240x150. */
    assert(compositor.move_surface_by_id(sid, 1500, 100));
    assert(send_token(p2c[1], 'B'));
    assert(pump_until_token(compositor, c2p[0]) == '3');
    assert(compositor.step(0) == 0);
    /* Native 1:1 split at physical x = 90 + 120 = 210: pixel 209 is red, 210 is green! */
    assert(pixel_at(out150, 209, 200) == 0xffe03030u);
    assert(pixel_at(out150, 210, 200) == 0xff30c040u);
    /* SSD titlebar scaled 1.5x: 32 * 1.5 = 48 physical px above y=150 -> [102..150). */
    assert(pixel_at(out150, 96, 108) == gfx::Color::rgb(32, 38, 52).to_argb());

    /* Step C: move onto MON-200 at logical (2300, 100) -> local (60, 100) -> phys (120, 200), 320x200. */
    assert(compositor.move_surface_by_id(sid, 2300, 100));
    assert(send_token(p2c[1], 'C'));
    assert(pump_until_token(compositor, c2p[0]) == '4');
    assert(compositor.step(0) == 0);
    g = compositor.surface_geometry_by_id(sid);
    assert(g.w == 160 && g.h == 100); /* wl_surface.set_buffer_scale(2) -> logical 160x100 */
    assert(pixel_at(out200, 120 + 159, 250) == 0xffe03030u);
    assert(pixel_at(out200, 120 + 160, 250) == 0xff30c040u);
    /* SSD titlebar scaled 2.0x: 32 * 2 = 64 physical px above y=200 -> [136..200), border 2px at 134..135. */
    assert(pixel_at(out200, 130, 134) == gfx::Color::rgb(96, 165, 250).to_argb());
    assert(pixel_at(out200, 130, 145) == gfx::Color::rgb(32, 38, 52).to_argb());

    /* Step D: maximize on MON-200 -> logical 640x448. */
    assert(compositor.maximize_surface_by_id(sid));
    assert(send_token(p2c[1], 'D'));
    assert(pump_until_token(compositor, c2p[0]) == '5');

    /* Step E: live scale change on MON-200 from 200% -> 150%. */
    assert(compositor.set_output_scale(id200, comp::SCALE_150));
    assert(compositor.step(0) == 0);
    assert(send_token(p2c[1], 'E'));
    assert(pump_until_token(compositor, c2p[0]) == '6');

    close(p2c[1]);
    close(c2p[0]);
    assert(pump_until_exit(compositor, pid) == 0);

    compositor.destroy();
    rmdir(tmp_dir);
}

void test_popup_geometry_solver() {
    gfx::Rect wa{0, 0, 640, 480};

    /* 1. Unconstrained dropdown below anchor_rect (BOTTOM_LEFT -> BOTTOM_RIGHT + offset). */
    comp::PopupPositionParams p{};
    p.width = 140;
    p.height = 100;
    p.anchor_rect = gfx::Rect{20, 30, 80, 24};
    p.anchor = XDG_POSITIONER_ANCHOR_BOTTOM_LEFT;
    p.gravity = XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT;
    p.constraint_adjustment = XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X |
                              XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y |
                              XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
                              XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y;
    p.offset_x = 4;
    p.offset_y = 2;
    gfx::Rect r = comp::solve_popup_geometry(p, 100, 100, wa);
    assert(r.x == 24 && r.y == 56 && r.w == 140 && r.h == 100);

    /* 2. Right & bottom edge overflow -> FLIP_X and FLIP_Y place popup left & above anchor. */
    p.anchor_rect = gfx::Rect{180, 90, 20, 20};
    p.offset_x = 0;
    p.offset_y = 0;
    /* Parent at (400, 340): anchor global=(580..600, 430..450). Unconstrained=(580,450,140,100)
     * overflows right (720>640) & bottom (550>480). Flip X -> right anchor=600, left gravity ->
     * gx=460 (rel 60); Flip Y -> top anchor=430, top gravity -> gy=330 (rel -10). */
    r = comp::solve_popup_geometry(p, 400, 340, wa);
    assert(r.x == 60 && r.y == -10 && r.w == 140 && r.h == 100);
    assert(400 + r.x >= 0 && 400 + r.x + r.w <= 640);
    assert(340 + r.y >= 0 && 340 + r.y + r.h <= 480);

    /* 3. Flip still constrained (anchor near middle-right) -> falls back to SLIDE_X on Monitor 2. */
    gfx::Rect wa2{640, 0, 800, 600};
    comp::PopupPositionParams ps{};
    ps.width = 500;
    ps.height = 100;
    ps.anchor_rect = gfx::Rect{0, 10, 40, 20};
    ps.anchor = XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT;
    ps.gravity = XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT;
    ps.constraint_adjustment = XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X |
                               XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X;
    /* Parent at (1000, 50) on Monitor 2 [640..1440): unconstrained gx=1040..1540 (overflows right);
     * flipped gx=1000-500=500 (<640, also constrained!); slide -> gx=1440-500=940 (rel -60). */
    r = comp::solve_popup_geometry(ps, 1000, 50, wa2);
    assert(r.x == -60 && r.y == 30 && r.w == 500 && r.h == 100);

    /* 4. Oversized popup with RESIZE_X | RESIZE_Y shrinks cleanly to fit work area. */
    comp::PopupPositionParams pr{};
    pr.width = 900;
    pr.height = 700;
    pr.anchor_rect = gfx::Rect{10, 10, 20, 20};
    pr.anchor = XDG_POSITIONER_ANCHOR_BOTTOM_LEFT;
    pr.gravity = XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT;
    pr.constraint_adjustment = XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
                               XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y |
                               XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_RESIZE_X |
                               XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_RESIZE_Y;
    r = comp::solve_popup_geometry(pr, 50, 50, wa);
    assert(50 + r.x == 0 && 50 + r.y == 0 && r.w == 640 && r.h == 480);
}

struct PopupTestClient;

struct PopupObj {
    PopupTestClient *owner;
    const char *tag;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surf;
    struct xdg_popup *popup;
    struct wl_buffer *buf;
    struct wl_shm_pool *pool;
    int shm_fd;
    void *shm_map;
    size_t shm_size;
    int32_t cfg_x;
    int32_t cfg_y;
    int32_t cfg_w;
    int32_t cfg_h;
    int configured;
    int repositioned_count;
    uint32_t last_reposition_token;
    int done_count;
    uint32_t color;
};

struct PopupTestClient {
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct wl_surface *win_surface;
    struct xdg_surface *win_xdg;
    struct xdg_toplevel *win_tl;
    struct zxdg_toplevel_decoration_v1 *win_deco;
    struct wl_buffer *win_buf;
    struct wl_shm_pool *win_pool;
    int win_shm_fd;
    void *win_shm_map;
    size_t win_shm_size;
    int win_configured;
    uint32_t enter_serial;
    uint32_t last_btn_serial;
    int btn_press_count;
    char done_order[8];
    int done_order_len;
};

void pt_ptr_enter(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf, wl_fixed_t x,
                  wl_fixed_t y) {
    (void)p;
    (void)sf;
    (void)x;
    static_cast<PopupTestClient *>(d)->enter_serial = s;
    (void)y;
}
void pt_ptr_leave(void *d, struct wl_pointer *p, uint32_t s, struct wl_surface *sf) {
    (void)d;
    (void)p;
    (void)s;
    (void)sf;
}
void pt_ptr_motion(void *d, struct wl_pointer *p, uint32_t t, wl_fixed_t x, wl_fixed_t y) {
    (void)d;
    (void)p;
    (void)t;
    (void)x;
    (void)y;
}
void pt_ptr_button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t t, uint32_t btn,
                   uint32_t state) {
    (void)p;
    (void)t;
    (void)btn;
    auto *c = static_cast<PopupTestClient *>(d);
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        c->last_btn_serial = serial;
        c->btn_press_count++;
    }
}
void pt_ptr_axis(void *d, struct wl_pointer *p, uint32_t t, uint32_t a, wl_fixed_t v) {
    (void)d;
    (void)p;
    (void)t;
    (void)a;
    (void)v;
}
void pt_ptr_frame(void *d, struct wl_pointer *p) {
    (void)d;
    (void)p;
}
void pt_ptr_axis_src(void *d, struct wl_pointer *p, uint32_t s) {
    (void)d;
    (void)p;
    (void)s;
}
void pt_ptr_axis_stop(void *d, struct wl_pointer *p, uint32_t t, uint32_t a) {
    (void)d;
    (void)p;
    (void)t;
    (void)a;
}
void pt_ptr_axis_disc(void *d, struct wl_pointer *p, uint32_t a, int32_t v) {
    (void)d;
    (void)p;
    (void)a;
    (void)v;
}
const struct wl_pointer_listener *get_pt_ptr_listener() {
    static struct wl_pointer_listener l;
    static bool ready = false;
    if (!ready) {
        memset(&l, 0, sizeof(l));
        l.enter = pt_ptr_enter;
        l.leave = pt_ptr_leave;
        l.motion = pt_ptr_motion;
        l.button = pt_ptr_button;
        l.axis = pt_ptr_axis;
        l.frame = pt_ptr_frame;
        l.axis_source = pt_ptr_axis_src;
        l.axis_stop = pt_ptr_axis_stop;
        l.axis_discrete = pt_ptr_axis_disc;
        ready = true;
    }
    return &l;
}

void pt_seat_caps(void *d, struct wl_seat *seat, uint32_t caps) {
    auto *c = static_cast<PopupTestClient *>(d);
    if ((caps & WL_SEAT_CAPABILITY_POINTER) != 0 && !c->pointer) {
        c->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(c->pointer, get_pt_ptr_listener(), c);
    }
}
void pt_seat_name(void *d, struct wl_seat *seat, const char *n) {
    (void)d;
    (void)seat;
    (void)n;
}
const struct wl_seat_listener pt_seat_listener = {pt_seat_caps, pt_seat_name};

void pt_reg_global(void *d, struct wl_registry *reg, uint32_t name, const char *iface,
                   uint32_t ver) {
    auto *c = static_cast<PopupTestClient *>(d);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        c->compositor = static_cast<struct wl_compositor *>(
            wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4u ? ver : 4u));
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        c->shm = static_cast<struct wl_shm *>(wl_registry_bind(reg, name, &wl_shm_interface, 1u));
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        c->seat = static_cast<struct wl_seat *>(
            wl_registry_bind(reg, name, &wl_seat_interface, ver < 7u ? ver : 7u));
        wl_seat_add_listener(c->seat, &pt_seat_listener, c);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        c->wm_base = static_cast<struct xdg_wm_base *>(
            wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 6u ? ver : 6u));
        xdg_wm_base_add_listener(c->wm_base, &xt_wm_listener, c);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        c->deco_mgr = static_cast<struct zxdg_decoration_manager_v1 *>(
            wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u));
    }
}
void pt_reg_remove(void *d, struct wl_registry *reg, uint32_t name) {
    (void)d;
    (void)reg;
    (void)name;
}
const struct wl_registry_listener pt_reg_listener = {pt_reg_global, pt_reg_remove};

void pt_win_xdg_cfg(void *d, struct xdg_surface *xs, uint32_t serial) {
    auto *c = static_cast<PopupTestClient *>(d);
    xdg_surface_ack_configure(xs, serial);
    c->win_configured++;
}
const struct xdg_surface_listener pt_win_xdg_listener = {pt_win_xdg_cfg};

void pt_commit_popup_buf(PopupObj *p, int32_t w, int32_t h) {
    if (p->buf) wl_buffer_destroy(p->buf);
    if (p->pool) wl_shm_pool_destroy(p->pool);
    if (p->shm_map && p->shm_map != MAP_FAILED) munmap(p->shm_map, p->shm_size);
    if (p->shm_fd >= 0) close(p->shm_fd);
    p->shm_size = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    p->shm_fd = memfd_create("pt-pop", MFD_CLOEXEC);
    assert(p->shm_fd >= 0 && ftruncate(p->shm_fd, static_cast<off_t>(p->shm_size)) == 0);
    p->shm_map = mmap(nullptr, p->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, p->shm_fd, 0);
    assert(p->shm_map != MAP_FAILED);
    auto *px = static_cast<uint32_t *>(p->shm_map);
    for (size_t i = 0; i < static_cast<size_t>(w) * static_cast<size_t>(h); i++) {
        px[i] = p->color;
    }
    p->pool = wl_shm_create_pool(p->owner->shm, p->shm_fd, static_cast<int32_t>(p->shm_size));
    p->buf = wl_shm_pool_create_buffer(p->pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
    wl_surface_attach(p->surface, p->buf, 0, 0);
    wl_surface_damage_buffer(p->surface, 0, 0, w, h);
    wl_surface_commit(p->surface);
}

void pt_pop_xdg_cfg(void *d, struct xdg_surface *xs, uint32_t serial) {
    auto *p = static_cast<PopupObj *>(d);
    xdg_surface_ack_configure(xs, serial);
    p->configured++;
    if (p->cfg_w > 0 && p->cfg_h > 0) {
        pt_commit_popup_buf(p, p->cfg_w, p->cfg_h);
    }
}
const struct xdg_surface_listener pt_pop_xdg_listener = {pt_pop_xdg_cfg};

void pt_pop_cfg(void *d, struct xdg_popup *pop, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)pop;
    auto *p = static_cast<PopupObj *>(d);
    p->cfg_x = x;
    p->cfg_y = y;
    p->cfg_w = w;
    p->cfg_h = h;
}
void pt_pop_done(void *d, struct xdg_popup *pop) {
    (void)pop;
    auto *p = static_cast<PopupObj *>(d);
    p->done_count++;
    if (p->owner && p->tag && p->owner->done_order_len < 7) {
        p->owner->done_order[p->owner->done_order_len++] = p->tag[0];
        p->owner->done_order[p->owner->done_order_len] = '\0';
    }
}
void pt_pop_repositioned(void *d, struct xdg_popup *pop, uint32_t token) {
    (void)pop;
    auto *p = static_cast<PopupObj *>(d);
    p->repositioned_count++;
    p->last_reposition_token = token;
}
const struct xdg_popup_listener pt_pop_listener = {
    pt_pop_cfg,
    pt_pop_done,
    pt_pop_repositioned,
};

void pt_destroy_popup(PopupObj *p) {
    if (p->popup) xdg_popup_destroy(p->popup);
    if (p->xdg_surf) xdg_surface_destroy(p->xdg_surf);
    if (p->surface) wl_surface_destroy(p->surface);
    if (p->buf) wl_buffer_destroy(p->buf);
    if (p->pool) wl_shm_pool_destroy(p->pool);
    if (p->shm_map && p->shm_map != MAP_FAILED) munmap(p->shm_map, p->shm_size);
    if (p->shm_fd >= 0) close(p->shm_fd);
    memset(p, 0, sizeof(*p));
    p->shm_fd = -1;
    p->shm_map = MAP_FAILED;
}

void test_xdg_popups_menus_submenus_tooltips_and_grabs() {
    char tmp_dir[] = "/tmp/brisa-comp-pop-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "POP-1"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-pop";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);

    int p2c[2];
    int c2p[2];
    assert(pipe(p2c) == 0 && pipe(c2p) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(p2c[1]);
        close(c2p[0]);
        struct wl_display *dpy = wl_display_connect("wayland-pop");
        if (!dpy) _exit(10);

        PopupTestClient c{};
        c.win_shm_fd = -1;
        c.win_shm_map = MAP_FAILED;
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &pt_reg_listener, &c);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (!c.compositor || !c.shm || !c.seat || !c.pointer || !c.wm_base || !c.deco_mgr)
            _exit(11);

        c.win_surface = wl_compositor_create_surface(c.compositor);
        c.win_xdg = xdg_wm_base_get_xdg_surface(c.wm_base, c.win_surface);
        xdg_surface_add_listener(c.win_xdg, &pt_win_xdg_listener, &c);
        c.win_tl = xdg_surface_get_toplevel(c.win_xdg);
        xdg_toplevel_add_listener(c.win_tl, get_hd_tl_listener(), &c);
        c.win_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(c.deco_mgr, c.win_tl);
        wl_surface_commit(c.win_surface);
        while (c.win_configured == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(12);
        }

        c.win_shm_size = 220u * 120u * 4u;
        c.win_shm_fd = memfd_create("pt-win", MFD_CLOEXEC);
        if (c.win_shm_fd < 0 || ftruncate(c.win_shm_fd, static_cast<off_t>(c.win_shm_size)) < 0)
            _exit(13);
        c.win_shm_map =
            mmap(nullptr, c.win_shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, c.win_shm_fd, 0);
        auto *wpx = static_cast<uint32_t *>(c.win_shm_map);
        for (size_t i = 0; i < 220u * 120u; i++) wpx[i] = 0xff305080u;
        c.win_pool =
            wl_shm_create_pool(c.shm, c.win_shm_fd, static_cast<int32_t>(c.win_shm_size));
        c.win_buf =
            wl_shm_pool_create_buffer(c.win_pool, 0, 220, 120, 220 * 4, WL_SHM_FORMAT_XRGB8888);
        wl_surface_attach(c.win_surface, c.win_buf, 0, 0);
        wl_surface_damage_buffer(c.win_surface, 0, 0, 220, 120);
        wl_surface_commit(c.win_surface);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '1')) _exit(14);

        /* Step A: parent moved to (400, 340); open ungrabbed tooltip near bottom-right corner. */
        if (read_token(p2c[0]) != 'A') _exit(15);
        PopupObj tip{};
        tip.owner = &c;
        tip.tag = "T";
        tip.shm_fd = -1;
        tip.shm_map = MAP_FAILED;
        tip.color = 0xffe8c820u;

        struct xdg_positioner *pos = xdg_wm_base_create_positioner(c.wm_base);
        xdg_positioner_set_size(pos, 160, 100);
        xdg_positioner_set_anchor_rect(pos, 180, 90, 20, 20);
        xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
        xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        xdg_positioner_set_constraint_adjustment(
            pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X |
                     XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y |
                     XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
                     XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
        xdg_positioner_set_reactive(pos);

        tip.surface = wl_compositor_create_surface(c.compositor);
        tip.xdg_surf = xdg_wm_base_get_xdg_surface(c.wm_base, tip.surface);
        xdg_surface_add_listener(tip.xdg_surf, &pt_pop_xdg_listener, &tip);
        tip.popup = xdg_surface_get_popup(tip.xdg_surf, c.win_xdg, pos);
        xdg_popup_add_listener(tip.popup, &pt_pop_listener, &tip);
        xdg_positioner_destroy(pos);
        wl_surface_commit(tip.surface);
        while (tip.configured == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(16);
        }
        wl_display_roundtrip(dpy);
        /* Must have flipped left & above anchor: x=40 (global 440), y=-10 (global 330). */
        if (tip.cfg_x != 40 || tip.cfg_y != -10 || tip.cfg_w != 160 || tip.cfg_h != 100) _exit(17);
        if (!send_token(c2p[1], '2')) _exit(18);

        /* Step B: reposition tooltip via xdg_popup.reposition(pos2, token=42). */
        if (read_token(p2c[0]) != 'B') _exit(19);
        struct xdg_positioner *pos2 = xdg_wm_base_create_positioner(c.wm_base);
        xdg_positioner_set_size(pos2, 120, 60);
        xdg_positioner_set_anchor_rect(pos2, 10, 10, 20, 20);
        xdg_positioner_set_anchor(pos2, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
        xdg_positioner_set_gravity(pos2, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        xdg_popup_reposition(tip.popup, pos2, 42u);
        xdg_positioner_destroy(pos2);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (tip.repositioned_count != 1 || tip.last_reposition_token != 42u || tip.cfg_x != 10 ||
            tip.cfg_y != 30 || tip.cfg_w != 120 || tip.cfg_h != 60) {
            _exit(20);
        }
        if (!send_token(c2p[1], '3')) _exit(21);

        /* Step C: destroy tooltip, wait for click on win1 at (100,100), open grabbed Menu. */
        if (read_token(p2c[0]) != 'C') _exit(22);
        pt_destroy_popup(&tip);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '4')) _exit(23);

        while (c.btn_press_count < 1) {
            if (wl_display_dispatch(dpy) < 0) _exit(24);
        }
        PopupObj menu{};
        menu.owner = &c;
        menu.tag = "M";
        menu.shm_fd = -1;
        menu.shm_map = MAP_FAILED;
        menu.color = 0xff20b060u;

        struct xdg_positioner *mpos = xdg_wm_base_create_positioner(c.wm_base);
        xdg_positioner_set_size(mpos, 140, 120);
        xdg_positioner_set_anchor_rect(mpos, 20, 20, 1, 1);
        xdg_positioner_set_anchor(mpos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
        xdg_positioner_set_gravity(mpos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        menu.surface = wl_compositor_create_surface(c.compositor);
        menu.xdg_surf = xdg_wm_base_get_xdg_surface(c.wm_base, menu.surface);
        xdg_surface_add_listener(menu.xdg_surf, &pt_pop_xdg_listener, &menu);
        menu.popup = xdg_surface_get_popup(menu.xdg_surf, c.win_xdg, mpos);
        xdg_popup_add_listener(menu.popup, &pt_pop_listener, &menu);
        xdg_popup_grab(menu.popup, c.seat, c.last_btn_serial);
        xdg_positioner_destroy(mpos);
        wl_surface_commit(menu.surface);
        while (menu.configured == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(25);
        }
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '5')) _exit(26);

        /* Step D: click inside Menu -> open nested grabbed Submenu parented to Menu. */
        while (c.btn_press_count < 2) {
            if (wl_display_dispatch(dpy) < 0) _exit(27);
        }
        PopupObj sub{};
        sub.owner = &c;
        sub.tag = "S";
        sub.shm_fd = -1;
        sub.shm_map = MAP_FAILED;
        sub.color = 0xffd04040u;

        struct xdg_positioner *spos = xdg_wm_base_create_positioner(c.wm_base);
        xdg_positioner_set_size(spos, 100, 80);
        xdg_positioner_set_anchor_rect(spos, 140, 20, 1, 1);
        xdg_positioner_set_anchor(spos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
        xdg_positioner_set_gravity(spos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        sub.surface = wl_compositor_create_surface(c.compositor);
        sub.xdg_surf = xdg_wm_base_get_xdg_surface(c.wm_base, sub.surface);
        xdg_surface_add_listener(sub.xdg_surf, &pt_pop_xdg_listener, &sub);
        sub.popup = xdg_surface_get_popup(sub.xdg_surf, menu.xdg_surf, spos);
        xdg_popup_add_listener(sub.popup, &pt_pop_listener, &sub);
        xdg_popup_grab(sub.popup, c.seat, c.last_btn_serial);
        xdg_positioner_destroy(spos);
        wl_surface_commit(sub.surface);
        while (sub.configured == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(28);
        }
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '6')) _exit(29);

        /* Step E: Escape dismisses Submenu then Menu in exact reverse LIFO order ("SM"). */
        while (sub.done_count == 0 || menu.done_count == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(30);
        }
        if (strcmp(c.done_order, "SM") != 0) _exit(31);
        pt_destroy_popup(&sub);
        pt_destroy_popup(&menu);
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '7')) _exit(32);

        /* Step F: open another grabbed Menu and verify outside-click dismissal sends popup_done. */
        while (c.btn_press_count < 3) {
            if (wl_display_dispatch(dpy) < 0) _exit(33);
        }
        PopupObj menu2{};
        menu2.owner = &c;
        menu2.tag = "X";
        menu2.shm_fd = -1;
        menu2.shm_map = MAP_FAILED;
        menu2.color = 0xff8040c0u;
        struct xdg_positioner *m2pos = xdg_wm_base_create_positioner(c.wm_base);
        xdg_positioner_set_size(m2pos, 120, 90);
        xdg_positioner_set_anchor_rect(m2pos, 10, 10, 1, 1);
        xdg_positioner_set_anchor(m2pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
        xdg_positioner_set_gravity(m2pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        menu2.surface = wl_compositor_create_surface(c.compositor);
        menu2.xdg_surf = xdg_wm_base_get_xdg_surface(c.wm_base, menu2.surface);
        xdg_surface_add_listener(menu2.xdg_surf, &pt_pop_xdg_listener, &menu2);
        menu2.popup = xdg_surface_get_popup(menu2.xdg_surf, c.win_xdg, m2pos);
        xdg_popup_add_listener(menu2.popup, &pt_pop_listener, &menu2);
        xdg_popup_grab(menu2.popup, c.seat, c.last_btn_serial);
        xdg_positioner_destroy(m2pos);
        wl_surface_commit(menu2.surface);
        while (menu2.configured == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(34);
        }
        wl_display_roundtrip(dpy);
        if (!send_token(c2p[1], '8')) _exit(35);

        while (menu2.done_count == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(36);
        }
        pt_destroy_popup(&menu2);

        wl_buffer_destroy(c.win_buf);
        wl_shm_pool_destroy(c.win_pool);
        munmap(c.win_shm_map, c.win_shm_size);
        close(c.win_shm_fd);
        zxdg_toplevel_decoration_v1_destroy(c.win_deco);
        xdg_toplevel_destroy(c.win_tl);
        xdg_surface_destroy(c.win_xdg);
        wl_surface_destroy(c.win_surface);
        zxdg_decoration_manager_v1_destroy(c.deco_mgr);
        xdg_wm_base_destroy(c.wm_base);
        wl_pointer_release(c.pointer);
        wl_seat_release(c.seat);
        wl_shm_destroy(c.shm);
        wl_compositor_destroy(c.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }
    close(p2c[0]);
    close(c2p[1]);

    auto send_abs = [&](int32_t x, int32_t y) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_ABS;
        e.x = x;
        e.y = y;
        compositor.feed_input_event(e);
    };
    auto send_btn = [&](uint16_t code, int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_BUTTON;
        e.code = code;
        e.value = val;
        compositor.feed_input_event(e);
    };
    auto send_key = [&](uint16_t code, int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_KEY;
        e.code = code;
        e.value = val;
        compositor.feed_input_event(e);
    };

    assert(pump_until_token(compositor, c2p[0]) == '1');
    uint32_t win_id = compositor.mapped_surface_id_at(0);
    assert(win_id != 0 && compositor.keyboard_focus_surface_id() == win_id);

    /* Step A: move parent near bottom-right corner and map ungrabbed tooltip. */
    assert(compositor.move_surface_by_id(win_id, 400, 340));
    assert(compositor.step(0) == 0);
    assert(send_token(p2c[1], 'A'));
    assert(pump_until_token(compositor, c2p[0]) == '2');
    assert(compositor.step(0) == 0);
    assert(compositor.mapped_surface_count() == 2);
    uint32_t tip_id = compositor.mapped_surface_id_at(1); /* stacked above parent */
    assert(tip_id != 0 && tip_id != win_id);
    assert(compositor.surface_is_popup(tip_id) && !compositor.surface_has_ssd(tip_id));
    assert(compositor.active_popup_grab_count() == 0);
    /* Ungrabbed tooltip MUST NOT steal keyboard focus from parent toplevel! */
    assert(compositor.keyboard_focus_surface_id() == win_id);
    gfx::Rect tg = compositor.surface_geometry_by_id(tip_id);
    assert(tg.x == 440 && tg.y == 330 && tg.w == 160 && tg.h == 100);
    assert(pixel_at(headless, 460, 350) == 0xffe8c820u);

    /* Step B: reposition tooltip via xdg_popup.reposition -> global (410, 370, 120, 60). */
    assert(send_token(p2c[1], 'B'));
    assert(pump_until_token(compositor, c2p[0]) == '3');
    assert(compositor.step(0) == 0);
    tg = compositor.surface_geometry_by_id(tip_id);
    assert(tg.x == 410 && tg.y == 370 && tg.w == 120 && tg.h == 60);
    assert(pixel_at(headless, 430, 390) == 0xffe8c820u);

    /* Moving parent moves attached tooltip along with it! */
    assert(compositor.move_surface_by_id(win_id, 100, 100));
    assert(compositor.step(0) == 0);
    tg = compositor.surface_geometry_by_id(tip_id);
    assert(tg.x == 110 && tg.y == 130);

    /* Step C: destroy tooltip, click inside win1 at (120, 120) -> open grabbed Menu. */
    assert(send_token(p2c[1], 'C'));
    assert(pump_until_token(compositor, c2p[0]) == '4');
    send_abs(120, 120);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(pump_until_token(compositor, c2p[0]) == '5');
    assert(compositor.step(0) == 0);
    assert(compositor.active_popup_grab_count() == 1);
    uint32_t menu_id = compositor.mapped_surface_id_at(1);
    assert(menu_id != 0 && compositor.surface_is_popup(menu_id));
    assert(compositor.keyboard_focus_surface_id() == menu_id);
    gfx::Rect mg = compositor.surface_geometry_by_id(menu_id);
    assert(mg.x == 120 && mg.y == 120 && mg.w == 140 && mg.h == 120);
    assert(pixel_at(headless, 150, 150) == 0xff20b060u);

    /* Step D: click INSIDE Menu at (150, 150) -> grab stays active and opens nested Submenu. */
    send_abs(150, 150);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(pump_until_token(compositor, c2p[0]) == '6');
    assert(compositor.step(0) == 0);
    assert(compositor.active_popup_grab_count() == 2);
    uint32_t sub_id = compositor.mapped_surface_id_at(2); /* stacked above Menu above win1 */
    assert(sub_id != 0 && compositor.surface_is_popup(sub_id));
    assert(compositor.keyboard_focus_surface_id() == sub_id);
    gfx::Rect sg = compositor.surface_geometry_by_id(sub_id);
    assert(sg.x == 260 && sg.y == 140 && sg.w == 100 && sg.h == 80);
    assert(pixel_at(headless, 280, 160) == 0xffd04040u);

    /* Step E: Escape dismisses Submenu then Menu and restores focus to win1! */
    send_key(KEY_ESC, 1);
    send_key(KEY_ESC, 0);
    assert(pump_until_token(compositor, c2p[0]) == '7');
    assert(compositor.step(0) == 0);
    assert(compositor.active_popup_grab_count() == 0);
    assert(compositor.mapped_surface_count() == 1);
    assert(compositor.keyboard_focus_surface_id() == win_id);

    /* Step F: open grabbed Menu again, then click OUTSIDE at (500, 400) -> dismissed cleanly! */
    send_abs(120, 120);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(pump_until_token(compositor, c2p[0]) == '8');
    assert(compositor.step(0) == 0);
    assert(compositor.active_popup_grab_count() == 1);
    assert(pixel_at(headless, 140, 140) == 0xff8040c0u);

    send_abs(500, 400);
    send_btn(BTN_LEFT, 1);
    send_btn(BTN_LEFT, 0);
    assert(pump_until_exit(compositor, pid) == 0);
    assert(compositor.active_popup_grab_count() == 0);
    assert(compositor.mapped_surface_count() == 0);

    close(p2c[1]);
    close(c2p[0]);
    compositor.destroy();
    rmdir(tmp_dir);
}

/* Maps a w x h XRGB8888 xdg_toplevel for c (SSD when deco_mgr is bound); returns false on error. */
bool crash_map_window(PopupTestClient &c, struct wl_display *dpy, int32_t w, int32_t h,
                      uint32_t color) {
    c.win_surface = wl_compositor_create_surface(c.compositor);
    c.win_xdg = xdg_wm_base_get_xdg_surface(c.wm_base, c.win_surface);
    xdg_surface_add_listener(c.win_xdg, &pt_win_xdg_listener, &c);
    c.win_tl = xdg_surface_get_toplevel(c.win_xdg);
    xdg_toplevel_add_listener(c.win_tl, get_hd_tl_listener(), &c);
    if (c.deco_mgr) {
        c.win_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(c.deco_mgr, c.win_tl);
    }
    wl_surface_commit(c.win_surface);
    while (c.win_configured == 0) {
        if (wl_display_dispatch(dpy) < 0) return false;
    }
    c.win_shm_size = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
    c.win_shm_fd = create_shm_fd(c.win_shm_size);
    if (c.win_shm_fd < 0) return false;
    c.win_shm_map =
        mmap(nullptr, c.win_shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, c.win_shm_fd, 0);
    if (c.win_shm_map == MAP_FAILED) return false;
    fill_u32(static_cast<uint32_t *>(c.win_shm_map),
             static_cast<size_t>(w) * static_cast<size_t>(h), color);
    c.win_pool = wl_shm_create_pool(c.shm, c.win_shm_fd, static_cast<int32_t>(c.win_shm_size));
    c.win_buf = wl_shm_pool_create_buffer(c.win_pool, 0, w, h, w * 4, WL_SHM_FORMAT_XRGB8888);
    wl_surface_attach(c.win_surface, c.win_buf, 0, 0);
    wl_surface_damage_buffer(c.win_surface, 0, 0, w, h);
    wl_surface_commit(c.win_surface);
    return wl_display_roundtrip(dpy) >= 0;
}

/*
 * Forked client for the crash test. Modes after mapping a window and acking '1':
 *   'S' survivor: waits for 'Q', then proves its connection still works (exit 0).
 *   'P' popup victim: after a click, sets a cursor surface, leaves a frame callback pending and
 *       opens a grabbed popup, acks '2', then waits to be killed.
 *   'M' move victim: waits to be killed (the parent holds an SSD titlebar move grab on it).
 *   'H' hung client: stops itself with SIGSTOP and never reads its socket again.
 *   'D' dispatches until the compositor connection is lost (exit 0).
 */
[[noreturn]] void crash_client_main(const char *sock, char mode, int ctl_rd, int ack_wr) {
    struct wl_display *dpy = wl_display_connect(sock);
    if (!dpy) _exit(10);
    PopupTestClient c{};
    c.win_shm_fd = -1;
    c.win_shm_map = MAP_FAILED;
    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &pt_reg_listener, &c);
    wl_display_roundtrip(dpy);
    wl_display_roundtrip(dpy);
    if (!c.compositor || !c.shm || !c.seat || !c.pointer || !c.wm_base || !c.deco_mgr) _exit(11);
    if (mode == 'S') {
        zxdg_decoration_manager_v1_destroy(c.deco_mgr); /* CSD: no titlebar */
        c.deco_mgr = nullptr;
    }
    wl_seat_get_keyboard(c.seat);
    uint32_t color = mode == 'S' ? 0xff207040u : 0xffa03030u;
    if (!crash_map_window(c, dpy, 200, 150, color)) _exit(12);
    if (!send_token(ack_wr, '1')) _exit(13);

    if (mode == 'S') {
        if (read_token(ctl_rd) != 'Q') _exit(14);
        _exit(wl_display_roundtrip(dpy) >= 0 ? 0 : 15);
    }
    if (mode == 'D') { /* expects the compositor to die under it */
        while (wl_display_dispatch(dpy) >= 0) {
        }
        _exit(0);
    }
    if (mode == 'H') {
        raise(SIGSTOP);
        /* Resumed: the compositor must have dropped us after our event buffer overflowed. */
        while (wl_display_dispatch(dpy) >= 0) {
        }
        _exit(0);
    }
    if (mode == 'P') {
        while (c.last_btn_serial == 0 || c.enter_serial == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(17);
        }
        /* Client cursor surface. */
        size_t cur_size = 16u * 16u * 4u;
        int cur_fd = create_shm_fd(cur_size);
        if (cur_fd < 0) _exit(18);
        void *cur_map = mmap(nullptr, cur_size, PROT_READ | PROT_WRITE, MAP_SHARED, cur_fd, 0);
        if (cur_map == MAP_FAILED) _exit(19);
        fill_u32(static_cast<uint32_t *>(cur_map), 16u * 16u, 0xff00ff00u);
        struct wl_shm_pool *cur_pool =
            wl_shm_create_pool(c.shm, cur_fd, static_cast<int32_t>(cur_size));
        struct wl_buffer *cur_buf =
            wl_shm_pool_create_buffer(cur_pool, 0, 16, 16, 64, WL_SHM_FORMAT_ARGB8888);
        struct wl_surface *cur_surf = wl_compositor_create_surface(c.compositor);
        wl_surface_attach(cur_surf, cur_buf, 0, 0);
        wl_surface_damage_buffer(cur_surf, 0, 0, 16, 16);
        wl_surface_commit(cur_surf);
        wl_pointer_set_cursor(c.pointer, c.enter_serial, cur_surf, 1, 1);
        /* Frame callback left pending when the client dies. */
        wl_surface_frame(c.win_surface);
        wl_surface_damage_buffer(c.win_surface, 0, 0, 200, 150);
        wl_surface_commit(c.win_surface);
        /* Grabbed popup menu. */
        PopupObj menu{};
        menu.owner = &c;
        menu.tag = "M";
        menu.shm_fd = -1;
        menu.shm_map = MAP_FAILED;
        menu.color = 0xff20b060u;
        struct xdg_positioner *pos = xdg_wm_base_create_positioner(c.wm_base);
        xdg_positioner_set_size(pos, 100, 80);
        xdg_positioner_set_anchor_rect(pos, 20, 20, 1, 1);
        xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_TOP_LEFT);
        xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        menu.surface = wl_compositor_create_surface(c.compositor);
        menu.xdg_surf = xdg_wm_base_get_xdg_surface(c.wm_base, menu.surface);
        xdg_surface_add_listener(menu.xdg_surf, &pt_pop_xdg_listener, &menu);
        menu.popup = xdg_surface_get_popup(menu.xdg_surf, c.win_xdg, pos);
        xdg_popup_add_listener(menu.popup, &pt_pop_listener, &menu);
        xdg_popup_grab(menu.popup, c.seat, c.last_btn_serial);
        xdg_positioner_destroy(pos);
        wl_surface_commit(menu.surface);
        while (menu.configured == 0) {
            if (wl_display_dispatch(dpy) < 0) _exit(20);
        }
        if (wl_display_roundtrip(dpy) < 0) _exit(21);
        if (!send_token(ack_wr, '2')) _exit(22);
    }
    for (;;) pause();
}

pid_t spawn_crash_client(const char *sock, char mode, int *ctl_wr, int *ack_rd) {
    int ctl[2];
    int ack[2];
    assert(pipe(ctl) == 0 && pipe(ack) == 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(ctl[1]);
        close(ack[0]);
        crash_client_main(sock, mode, ctl[0], ack[1]);
    }
    close(ctl[0]);
    close(ack[1]);
    *ctl_wr = ctl[1];
    *ack_rd = ack[0];
    return pid;
}

/* Kills pid with SIGKILL, reaps it, and lets the compositor process the disconnect. */
void kill_crash_client(comp::Compositor &compositor, pid_t pid) {
    assert(kill(pid, SIGKILL) == 0);
    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    for (int i = 0; i < 20; i++) {
        assert(compositor.step(2) >= 0);
    }
}

void test_client_crash_resilience() {
    char tmp_dir[] = "/tmp/brisa-comp-crash-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "CRASH-1"));
    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-crash";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;
    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);
    const uint32_t backdrop = pixel_at(headless, 5, 5);

    auto send_abs = [&](int32_t x, int32_t y) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_ABS;
        e.x = x;
        e.y = y;
        compositor.feed_input_event(e);
    };
    auto send_btn = [&](int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_POINTER_BUTTON;
        e.code = BTN_LEFT;
        e.value = val;
        compositor.feed_input_event(e);
    };
    auto send_key = [&](uint16_t code, int32_t val) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_KEY;
        e.code = code;
        e.value = val;
        compositor.feed_input_event(e);
    };

    /* Survivor window at (64,64) 200x150 (CSD, no titlebar). */
    int s_ctl = -1;
    int s_ack = -1;
    pid_t s_pid = spawn_crash_client("wayland-crash", 'S', &s_ctl, &s_ack);
    assert(pump_until_token(compositor, s_ack) == '1');
    uint32_t s_id = compositor.mapped_surface_id_at(0);
    assert(s_id != 0 && compositor.keyboard_focus_surface_id() == s_id);
    gfx::Rect sg = compositor.surface_geometry_by_id(s_id);

    /* 1. Popup victim dies holding a popup grab, a cursor surface, a pending frame callback,
     *    keyboard focus and a held (repeating) key. */
    int v_ctl = -1;
    int v_ack = -1;
    pid_t v_pid = spawn_crash_client("wayland-crash", 'P', &v_ctl, &v_ack);
    assert(pump_until_token(compositor, v_ack) == '1');
    uint32_t v_id = compositor.mapped_surface_id_at(1);
    assert(v_id != 0 && v_id != s_id && compositor.keyboard_focus_surface_id() == v_id);
    gfx::Rect vg = compositor.surface_geometry_by_id(v_id);
    int32_t vx = vg.x + vg.w - 10; /* victim-only pixel outside the survivor */
    int32_t vy = vg.y + vg.h - 10;
    assert(vx >= sg.x + sg.w || vy >= sg.y + sg.h);
    send_abs(vg.x + 10, vg.y + 10);
    send_btn(1);
    send_btn(0);
    assert(pump_until_token(compositor, v_ack) == '2');
    assert(compositor.step(0) == 0);
    assert(compositor.active_popup_grab_count() == 1);
    assert(compositor.mapped_surface_count() == 3);
    send_key(KEY_A, 1);
    assert(compositor.step(0) == 0);
    assert(pixel_at(headless, vx, vy) == 0xffa03030u);
    const uint32_t client_cursor = 0xff00ff00u;
    assert(pixel_at(headless, vg.x + 12, vg.y + 12) == client_cursor);

    kill_crash_client(compositor, v_pid);
    close(v_ctl);
    close(v_ack);
    assert(compositor.active_popup_grab_count() == 0);
    assert(compositor.mapped_surface_count() == 1);
    assert(compositor.mapped_surface_id_at(0) == s_id);
    assert(compositor.keyboard_focus_surface_id() == s_id);
    comp::CompositorStats st = compositor.stats();
    assert(st.active_clients == 1 && st.active_surfaces == 1);
    assert(pixel_at(headless, vx, vy) == backdrop);
    assert(pixel_at(headless, vg.x + 12, vg.y + 12) != client_cursor); /* default arrow back */
    send_key(KEY_A, 0);
    send_abs(sg.x + 20, sg.y + 20);
    send_btn(1);
    send_btn(0);
    assert(compositor.step(0) == 0);
    assert(compositor.pointer_focus_surface_id() == s_id);
    assert(compositor.keyboard_focus_surface_id() == s_id);

    /* 2. Move victim dies while the user drags its SSD titlebar (button still held). */
    v_pid = spawn_crash_client("wayland-crash", 'M', &v_ctl, &v_ack);
    assert(pump_until_token(compositor, v_ack) == '1');
    v_id = compositor.mapped_surface_id_at(1);
    assert(v_id != 0 && v_id != s_id);
    vg = compositor.surface_geometry_by_id(v_id);
    send_abs(vg.x + 20, vg.y - comp::SSD_TITLEBAR_HEIGHT / 2);
    send_btn(1);
    send_abs(vg.x + 50, vg.y - comp::SSD_TITLEBAR_HEIGHT / 2 + 30);
    assert(compositor.step(0) == 0);
    gfx::Rect moved = compositor.surface_geometry_by_id(v_id);
    assert(moved.x == vg.x + 30 && moved.y == vg.y + 30);

    kill_crash_client(compositor, v_pid);
    close(v_ctl);
    close(v_ack);
    send_abs(vg.x + 120, vg.y + 90);
    send_btn(0);
    assert(compositor.step(0) == 0);
    assert(compositor.mapped_surface_count() == 1);
    gfx::Rect sg2 = compositor.surface_geometry_by_id(s_id);
    assert(sg2.x == sg.x && sg2.y == sg.y);
    assert(compositor.keyboard_focus_surface_id() == s_id);
    assert(compositor.stats().active_clients == 1);

    /* 3. A hung client that never reads its socket must not stall the compositor: once its
     *    event buffer overflows, further events are dropped (non-blocking sockets), and the
     *    client is disconnected as soon as it resumes. */
    v_pid = spawn_crash_client("wayland-crash", 'H', &v_ctl, &v_ack);
    assert(pump_until_token(compositor, v_ack) == '1');
    int status = 0;
    assert(waitpid(v_pid, &status, WUNTRACED) == v_pid && WIFSTOPPED(status));
    v_id = compositor.mapped_surface_id_at(1);
    vg = compositor.surface_geometry_by_id(v_id);
    assert(compositor.stats().active_clients == 2);
    struct timespec t0{};
    struct timespec t1{};
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < 40000; i++) { /* ~1 MiB of pointer events, far beyond the socket */
        send_abs(vg.x + 10 + (i % 50), vg.y + 10 + (i % 7));
        if (i % 64 == 0) {
            assert(compositor.step(0) >= 0);
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    assert(elapsed_ms < 5000);
    assert(compositor.keyboard_focus_surface_id() == v_id);
    assert(kill(v_pid, SIGCONT) == 0);
    assert(pump_until_exit(compositor, v_pid) == 0);
    assert(compositor.mapped_surface_count() == 1 && compositor.mapped_surface_id_at(0) == s_id);
    assert(compositor.keyboard_focus_surface_id() == s_id);
    assert(compositor.stats().active_clients == 1);
    close(v_ctl);
    close(v_ack);

    /* 4. Raw sockets sending garbage or a truncated message, then vanishing. */
    const uint32_t garbage[4] = {0xdeadbeefu, 0xffffffffu, 0x12345678u, 0u};
    const uint32_t truncated[2] = {1u, (512u << 16) | 1u}; /* wl_display.get_registry, 512 B */
    const void *payloads[2] = {garbage, truncated};
    const size_t sizes[2] = {sizeof(garbage), sizeof(truncated)};
    for (int k = 0; k < 2; k++) {
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        assert(fd >= 0);
        struct sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        snprintf(addr.sun_path, sizeof(addr.sun_path), "%s/wayland-crash", tmp_dir);
        assert(connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) == 0);
        assert(compositor.step(0) >= 0);
        assert(write(fd, payloads[k], sizes[k]) == static_cast<ssize_t>(sizes[k]));
        assert(compositor.step(0) >= 0);
        close(fd);
        for (int i = 0; i < 5; i++) {
            assert(compositor.step(1) >= 0);
        }
        assert(compositor.stats().active_clients == 1);
    }

    /* The survivor never noticed: its connection still round-trips. */
    assert(send_token(s_ctl, 'Q'));
    assert(pump_until_exit(compositor, s_pid) == 0);
    close(s_ctl);
    close(s_ack);
    assert(compositor.mapped_surface_count() == 0 && compositor.stats().active_clients == 0);
    compositor.destroy();
    rmdir(tmp_dir);
}

struct KeeperTestArg {
    char counter_path[128];
    bool crash_immediately;
};

/* Increments the instance counter file and returns the new value. */
int bump_instance_counter(const char *path) {
    int n = 0;
    FILE *f = fopen(path, "r");
    if (f) {
        if (fscanf(f, "%d", &n) != 1) n = 0;
        fclose(f);
    }
    f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "%d\n", ++n);
    fclose(f);
    return n;
}

/* Keeper instance: the first one crashes once a window is mapped; later ones run until SIGTERM. */
int keeper_test_instance(int listen_fd, void *arg) {
    auto *a = static_cast<KeeperTestArg *>(arg);
    int n = bump_instance_counter(a->counter_path);
    struct rlimit no_core{0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
    if (a->crash_immediately) raise(SIGSEGV);

    comp::HeadlessOutput out;
    if (!out.init(320, 240, 60, "KEEP-1")) return 2;
    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-keep";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = true;
    cfg.use_listen_fd = true;
    cfg.listen_fd = listen_fd;
    comp::Compositor compositor;
    if (!compositor.init(out.output(), cfg)) return 3;
    if (n == 1) {
        for (int i = 0; i < 1000 && compositor.mapped_surface_count() == 0; i++) {
            compositor.step(10);
        }
        raise(SIGSEGV);
    }
    return compositor.run() == 0 ? 0 : 4;
}

/* Waits up to timeout_ms for pid to exit; returns its wait status or -1 on timeout. */
int wait_status_timeout(pid_t pid, int timeout_ms) {
    for (int t = 0; t < timeout_ms; t += 10) {
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) == pid) return status;
        usleep(10000);
    }
    return -1;
}

char read_token_timeout(int fd, int timeout_ms) {
    struct pollfd pfd{fd, POLLIN, 0};
    char tok = 0;
    if (poll(&pfd, 1, timeout_ms) == 1 && read(fd, &tok, 1) == 1) return tok;
    return 0;
}

pid_t spawn_keeper(KeeperTestArg *arg) {
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        _exit(comp::run_respawning("wayland-keep", keeper_test_instance, arg));
    }
    return pid;
}

void test_compositor_crash_restart_keeper() {
    char tmp_dir[] = "/tmp/brisa-comp-keep-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);
    char sock_path[160];
    snprintf(sock_path, sizeof(sock_path), "%s/wayland-keep", tmp_dir);
    char lock_path[170];
    snprintf(lock_path, sizeof(lock_path), "%s.lock", sock_path);

    KeeperTestArg arg{};
    snprintf(arg.counter_path, sizeof(arg.counter_path), "%s/count", tmp_dir);
    pid_t keeper = spawn_keeper(&arg);
    struct stat sb{};
    for (int i = 0; i < 200 && stat(sock_path, &sb) != 0; i++) usleep(10000);
    assert(S_ISSOCK(sb.st_mode));

    /* A second keeper (or compositor) on the same socket is refused by the lock. */
    pid_t rival = spawn_keeper(&arg);
    int st = wait_status_timeout(rival, 5000);
    assert(st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 1);

    /* Client A maps a window; the first instance then crashes under it. */
    int a_ctl = -1;
    int a_ack = -1;
    pid_t a_pid = spawn_crash_client("wayland-keep", 'D', &a_ctl, &a_ack);
    assert(read_token_timeout(a_ack, 5000) == '1');
    st = wait_status_timeout(a_pid, 5000);
    assert(st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    close(a_ctl);
    close(a_ack);

    /* Client B connects right away (during the restart delay) and is served by instance 2. */
    int b_ctl = -1;
    int b_ack = -1;
    pid_t b_pid = spawn_crash_client("wayland-keep", 'S', &b_ctl, &b_ack);
    assert(read_token_timeout(b_ack, 5000) == '1');
    assert(send_token(b_ctl, 'Q'));
    st = wait_status_timeout(b_pid, 5000);
    assert(st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    close(b_ctl);
    close(b_ack);
    assert(bump_instance_counter(arg.counter_path) == 3); /* two instances ran */

    /* SIGTERM stops the keeper and its instance cleanly and removes the socket. */
    assert(kill(keeper, SIGTERM) == 0);
    st = wait_status_timeout(keeper, 5000);
    assert(st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    assert(stat(sock_path, &sb) != 0 && stat(lock_path, &sb) != 0);

    /* An instance that always crashes is retried with backoff, then the keeper gives up. */
    unlink(arg.counter_path);
    arg.crash_immediately = true;
    struct timespec t0{};
    struct timespec t1{};
    clock_gettime(CLOCK_MONOTONIC, &t0);
    keeper = spawn_keeper(&arg);
    st = wait_status_timeout(keeper, 10000);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    assert(st != -1 && WIFEXITED(st) && WEXITSTATUS(st) == 1);
    assert(bump_instance_counter(arg.counter_path) == comp::RESPAWN_MAX_QUICK_CRASHES + 1);
    long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
    assert(elapsed_ms >= 100 + 200 + 400 + 800);
    assert(stat(sock_path, &sb) != 0);

    unlink(arg.counter_path);
    rmdir(tmp_dir);
}

void test_vt_shortcuts_and_session_suspend_resume() {
    /* Verify Ctrl+Alt+F1..F6 map to VT 1..6 and never hijack Alt+F4 or plain function keys. */
    uint32_t ctrl_alt = GFX_MOD_CTRL | GFX_MOD_ALT;
    assert(comp::vt_target_for_shortcut(KEY_F1, ctrl_alt) == 1);
    assert(comp::vt_target_for_shortcut(KEY_F2, ctrl_alt) == 2);
    assert(comp::vt_target_for_shortcut(KEY_F3, ctrl_alt) == 3);
    assert(comp::vt_target_for_shortcut(KEY_F6, ctrl_alt) == 6);
    assert(comp::vt_target_for_shortcut(KEY_F4, GFX_MOD_ALT) == 0);
    assert(comp::vt_target_for_shortcut(KEY_F2, GFX_MOD_CTRL) == 0);
    assert(comp::vt_target_for_shortcut(KEY_F2, ctrl_alt | GFX_MOD_SHIFT) == 0);
    assert(comp::vt_target_for_shortcut(KEY_F12, ctrl_alt) == 0);
    assert(comp::vt_target_for_shortcut(KEY_BACKSPACE, ctrl_alt) == 0);

    char tmp_dir[] = "/tmp/brisa-comp-vt-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput out1;
    comp::HeadlessOutput out2;
    assert(out1.init(320, 240, 60, "VT-1"));
    assert(out2.init(320, 240, 60, "VT-2"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-vt";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(out1.output(), cfg, 0, 0));
    assert(compositor.add_output(out2.output(), 320, 0) != 0);
    assert(!compositor.attach_vt(-1));
    assert(!compositor.vt_attached());
    assert(compositor.session_active());
    assert(compositor.step(0) == 0);

    /* Connect a client and map its surface before suspending the session (VT switch to tty2). */
    int c_ctl = -1;
    int c_ack = -1;
    pid_t c_pid = spawn_crash_client("wayland-vt", 'S', &c_ctl, &c_ack);
    assert(pump_until_token(compositor, c_ack) == '1');
    assert(compositor.step(0) == 0);
    uint32_t sid = compositor.mapped_surface_id_at(0);
    assert(sid != 0 && compositor.keyboard_focus_surface_id() == sid);

    /* Press Ctrl+Alt right before suspend to verify modifiers do not stick across VT switches. */
    struct gfx_input_event kctrl{};
    kctrl.type = GFX_INPUT_KEY;
    kctrl.code = KEY_LEFTCTRL;
    kctrl.value = 1;
    compositor.feed_input_event(kctrl);
    struct gfx_input_event kalt{};
    kalt.type = GFX_INPUT_KEY;
    kalt.code = KEY_LEFTALT;
    kalt.value = 1;
    compositor.feed_input_event(kalt);

    uint64_t flips_before = out1.flip_count();
    int32_t ptr_x_before = compositor.pointer_x();
    compositor.suspend_session();
    assert(!compositor.session_active());
    assert(out1.suspend_count() == 1 && out2.suspend_count() == 1);
    assert(compositor.keyboard_focus_surface_id() == 0);
    assert(compositor.pointer_focus_surface_id() == 0);

    /* Input and rendering are paused while suspended (other VT owns display and keyboard). */
    struct gfx_input_event rel{};
    rel.type = GFX_INPUT_POINTER_MOTION;
    rel.dx = 40;
    rel.dy = 25;
    compositor.feed_input_event(rel);
    assert(compositor.pointer_x() == ptr_x_before);
    assert(compositor.step(0) == 0);
    assert(out1.flip_count() == flips_before);

    /* Returning to tty1 resumes both outputs, restores focus, and repaints the client surface. */
    compositor.resume_session();
    assert(compositor.session_active());
    assert(out1.resume_count() == 1 && out2.resume_count() == 1);
    assert(compositor.keyboard_focus_surface_id() == sid);
    assert(compositor.step(0) == 0);
    assert(out1.flip_count() > flips_before);

    /* Pointer motion works again, and Backspace does not stop compositor (Ctrl+Alt were cleared). */
    compositor.feed_input_event(rel);
    assert(compositor.pointer_x() == ptr_x_before + 40);
    struct gfx_input_event kbs{};
    kbs.type = GFX_INPUT_KEY;
    kbs.code = KEY_BACKSPACE;
    kbs.value = 1;
    compositor.feed_input_event(kbs);
    assert(compositor.running());

    /* Client survived the VT switch intact and disconnects cleanly on request. */
    assert(send_token(c_ctl, 'Q'));
    assert(pump_until_exit(compositor, c_pid) == 0);
    close(c_ctl);
    close(c_ack);

    compositor.destroy();
    rmdir(tmp_dir);
}

void test_xkb_keymap_with_libxkbcommon() {
    struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    assert(ctx != nullptr);

    const char *paths[] = {
        "share/keymaps/us.map",
        "share/keymaps/es.map",
        "share/keymaps/latam.map",
    };
    char buf[32768];
    for (size_t i = 0; i < 3; i++) {
        struct gfx_keymap km;
        gfx_keymap_init(&km);
        assert(gfx_keymap_load_file(&km, paths[i]) == 0);
        size_t len = comp::generate_xkb_keymap(&km, buf, sizeof(buf));
        assert(len > 0);

        struct xkb_keymap *xkm = xkb_keymap_new_from_string(
            ctx, buf, XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
        assert(xkm != nullptr);

        struct xkb_state *st = xkb_state_new(xkm);
        assert(st != nullptr);

        char utf8[16];
        /* Plain 'a' (evdev KEY_A=30 -> XKB keycode 38). */
        assert(xkb_state_key_get_utf8(st, KEY_A + 8, utf8, sizeof(utf8)) == 1);
        assert(strcmp(utf8, "a") == 0);
        assert(xkb_state_key_get_one_sym(st, KEY_ENTER + 8) == XKB_KEY_Return);
        assert(xkb_state_key_get_one_sym(st, KEY_BACKSPACE + 8) == XKB_KEY_BackSpace);

        /* Shift + 'a' -> 'A'. */
        xkb_state_update_key(st, KEY_LEFTSHIFT + 8, XKB_KEY_DOWN);
        assert(xkb_state_key_get_utf8(st, KEY_A + 8, utf8, sizeof(utf8)) == 1);
        assert(strcmp(utf8, "A") == 0);
        xkb_state_update_key(st, KEY_LEFTSHIFT + 8, XKB_KEY_UP);

        if (i == 1) {
            /* Spanish: semicolon key produces 'ñ', AltGr+e produces '€'. */
            assert(xkb_state_key_get_utf8(st, KEY_SEMICOLON + 8, utf8, sizeof(utf8)) == 2);
            assert(strcmp(utf8, "\xc3\xb1") == 0);
            xkb_state_update_key(st, KEY_RIGHTALT + 8, XKB_KEY_DOWN);
            assert(xkb_state_key_get_utf8(st, KEY_E + 8, utf8, sizeof(utf8)) == 3);
            assert(strcmp(utf8, "\xe2\x82\xac") == 0);
            xkb_state_update_key(st, KEY_RIGHTALT + 8, XKB_KEY_UP);
        } else if (i == 2) {
            /* Latin American: AltGr+q produces '@'. */
            xkb_state_update_key(st, KEY_RIGHTALT + 8, XKB_KEY_DOWN);
            assert(xkb_state_key_get_utf8(st, KEY_Q + 8, utf8, sizeof(utf8)) == 1);
            assert(strcmp(utf8, "@") == 0);
            xkb_state_update_key(st, KEY_RIGHTALT + 8, XKB_KEY_UP);
        }

        xkb_state_unref(st);
        xkb_keymap_unref(xkm);
    }

    xkb_context_unref(ctx);
}

void test_third_party_havoc_client() {
    assert(access("./build/havoc", X_OK) == 0);

    char tmp_dir[] = "/tmp/brisa-comp-havoc-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput out;
    assert(out.init(800, 600, 60, "HAVOC-1"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-havoc";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(out.output(), cfg, 0, 0, comp::SCALE_150));
    assert(compositor.step(0) == 0);

    char marker_path[256];
    snprintf(marker_path, sizeof(marker_path), "%s/ok", tmp_dir);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        setenv("WAYLAND_DISPLAY", "wayland-havoc", 1);
        setenv("HOME", tmp_dir, 1);
        char *const argv[] = {const_cast<char *>("./build/havoc"),
                              const_cast<char *>("/bin/sh"), nullptr};
        execv("./build/havoc", argv);
        _exit(127);
    }

    /* Pump compositor until unmodified havoc maps its xdg_toplevel surface. */
    for (int i = 0; i < 400 && compositor.mapped_surface_count() == 0; i++) {
        compositor.step(10);
    }
    assert(compositor.mapped_surface_count() == 1);
    uint32_t sid = compositor.mapped_surface_id_at(0);
    assert(sid != 0);
    assert(compositor.surface_has_ssd(sid));
    assert(compositor.keyboard_focus_surface_id() == sid);

    /* Wait briefly for shell inside havoc PTY and cursor commit to settle. */
    for (int i = 0; i < 40; i++) {
        compositor.step(10);
    }
    /* Cursor surface commit before wl_pointer.set_cursor must not map or steal focus (BUG-009). */
    assert(compositor.mapped_surface_count() == 1);
    assert(compositor.keyboard_focus_surface_id() == sid);

    gfx::Rect geom = compositor.surface_geometry_by_id(sid);
    assert(geom.w >= 120 && geom.h >= 80);

    /* Confirm havoc rendered non-backdrop terminal pixels inside its physical window bounds. */
    uint32_t backdrop = gfx::Color::rgb(18, 28, 46).to_argb();
    int32_t px0 = (geom.x * 150) / 100 + 8;
    int32_t py0 = (geom.y * 150) / 100 + 8;
    int32_t px1 = px0 + 120;
    int32_t py1 = py0 + 80;
    if (px1 > out.width()) px1 = out.width();
    if (py1 > out.height()) py1 = out.height();
    size_t non_backdrop = 0;
    uint32_t first_col = 0;
    bool has_two_colors = false;
    for (int32_t py = py0; py < py1; py++) {
        for (int32_t px = px0; px < px1; px++) {
            uint32_t c = pixel_at(out, px, py);
            if (c != backdrop) {
                if (non_backdrop == 0) {
                    first_col = c;
                } else if (c != first_col) {
                    has_two_colors = true;
                }
                non_backdrop++;
            }
        }
    }
    assert(non_backdrop > 2000 && has_two_colors);

    /* Type a simple command (`touch <marker>\n`) via evdev keycodes into havoc. */
    auto tap_key = [&](uint16_t code, bool shift) {
        struct gfx_input_event e{};
        e.type = GFX_INPUT_KEY;
        if (shift) {
            e.code = KEY_LEFTSHIFT;
            e.value = 1;
            compositor.feed_input_event(e);
        }
        e.code = code;
        e.value = 1;
        compositor.feed_input_event(e);
        e.value = 0;
        compositor.feed_input_event(e);
        if (shift) {
            e.code = KEY_LEFTSHIFT;
            e.value = 0;
            compositor.feed_input_event(e);
        }
        compositor.step(5);
    };

    auto type_ascii = [&](const char *s) {
        for (const char *p = s; *p != '\0'; p++) {
            char c = *p;
            uint16_t code = 0;
            bool shift = false;
            if (c >= 'a' && c <= 'z') {
                static const uint16_t alpha[26] = {
                    KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
                    KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
                    KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
                };
                code = alpha[c - 'a'];
            } else if (c >= 'A' && c <= 'Z') {
                static const uint16_t alpha[26] = {
                    KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
                    KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
                    KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z,
                };
                code = alpha[c - 'A'];
                shift = true;
            } else if (c >= '1' && c <= '9') {
                code = static_cast<uint16_t>(KEY_1 + (c - '1'));
            } else if (c == '0') {
                code = KEY_0;
            } else if (c == ' ') {
                code = KEY_SPACE;
            } else if (c == '/') {
                code = KEY_SLASH;
            } else if (c == '-') {
                code = KEY_MINUS;
            } else if (c == '.') {
                code = KEY_DOT;
            } else if (c == '_') {
                code = KEY_MINUS;
                shift = true;
            } else if (c == '\n') {
                code = KEY_ENTER;
            }
            assert(code != 0);
            tap_key(code, shift);
        }
    };

    char cmd[320];
    snprintf(cmd, sizeof(cmd), "touch %s\n", marker_path);
    type_ascii(cmd);

    struct stat sb{};
    for (int i = 0; i < 300 && stat(marker_path, &sb) != 0; i++) {
        compositor.step(10);
    }
    assert(stat(marker_path, &sb) == 0);

    /* Close havoc via Alt+F4 (xdg_toplevel.close) and verify clean exit. */
    struct gfx_input_event kalt{};
    kalt.type = GFX_INPUT_KEY;
    kalt.code = KEY_LEFTALT;
    kalt.value = 1;
    compositor.feed_input_event(kalt);
    struct gfx_input_event kf4{};
    kf4.type = GFX_INPUT_KEY;
    kf4.code = KEY_F4;
    kf4.value = 1;
    compositor.feed_input_event(kf4);
    kf4.value = 0;
    compositor.feed_input_event(kf4);
    kalt.value = 0;
    compositor.feed_input_event(kalt);

    assert(pump_until_exit(compositor, pid) == 0);
    assert(compositor.mapped_surface_count() == 0);
    for (int i = 0; i < 4; i++) {
        compositor.step(10);
    }
    assert(pixel_at(out, (geom.x * 150) / 100 + 20,
                    ((geom.y - comp::SSD_TITLEBAR_HEIGHT / 2) * 150) / 100) == backdrop);
    assert(pixel_at(out, (geom.x * 150) / 100 - 1,
                    ((geom.y - comp::SSD_TITLEBAR_HEIGHT) * 150) / 100 - 1) == backdrop);
    assert(pixel_at(out, (geom.x * 150) / 100 + 20, (geom.y * 150) / 100 + 20) == backdrop);

    unlink(marker_path);
    compositor.destroy();
    rmdir(tmp_dir);
}

struct MockGlState {
    GLint vp_w;
    GLint vp_h;
    bool scissor_enabled;
    GLint sc_x;
    GLint sc_y;
    GLsizei sc_w;
    GLsizei sc_h;
    bool blend_enabled;
    GLenum blend_src;
    GLenum blend_dst;
    GLfloat clear_r;
    GLfloat clear_g;
    GLfloat clear_b;
    GLuint clear_calls;
    GLuint draw_calls;
    GLuint next_id;
    GLuint bound_tex;
    GLint mag_filter;
    GLuint tex_image_calls;
    GLuint tex_sub_calls;
    GLint last_sub_x;
    GLint last_sub_y;
    GLsizei last_sub_w;
    GLsizei last_sub_h;
    uint32_t last_uploaded_px[64];
    GLuint active_prog;
    GLfloat u_color[4];
    GLfloat u_swap_rb;
    GLfloat u_force_opaque;
    GLuint deleted_textures;
    GLuint deleted_programs;
};

MockGlState *g_mock_gl = nullptr;

void m_viewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    (void)x;
    (void)y;
    g_mock_gl->vp_w = w;
    g_mock_gl->vp_h = h;
}
void m_scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
    g_mock_gl->sc_x = x;
    g_mock_gl->sc_y = y;
    g_mock_gl->sc_w = w;
    g_mock_gl->sc_h = h;
}
void m_enable(GLenum cap) {
    if (cap == GL_SCISSOR_TEST) g_mock_gl->scissor_enabled = true;
    if (cap == GL_BLEND) g_mock_gl->blend_enabled = true;
}
void m_disable(GLenum cap) {
    if (cap == GL_SCISSOR_TEST) g_mock_gl->scissor_enabled = false;
    if (cap == GL_BLEND) g_mock_gl->blend_enabled = false;
}
void m_clear_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    (void)a;
    g_mock_gl->clear_r = r;
    g_mock_gl->clear_g = g;
    g_mock_gl->clear_b = b;
}
void m_clear(GLbitfield mask) {
    (void)mask;
    g_mock_gl->clear_calls++;
}
void m_blend_func(GLenum s, GLenum d) {
    g_mock_gl->blend_src = s;
    g_mock_gl->blend_dst = d;
}
GLuint m_create_shader(GLenum t) {
    (void)t;
    return ++g_mock_gl->next_id;
}
void m_shader_source(GLuint s, GLsizei c, const GLchar *const *str, const GLint *l) {
    (void)s;
    (void)c;
    (void)str;
    (void)l;
}
void m_compile_shader(GLuint s) { (void)s; }
void m_get_shaderiv(GLuint s, GLenum p, GLint *out) {
    (void)s;
    if (p == GL_COMPILE_STATUS) *out = GL_TRUE;
}
void m_delete_shader(GLuint s) { (void)s; }
GLuint m_create_program(void) { return ++g_mock_gl->next_id; }
void m_attach_shader(GLuint p, GLuint s) {
    (void)p;
    (void)s;
}
void m_link_program(GLuint p) { (void)p; }
void m_get_programiv(GLuint p, GLenum pname, GLint *out) {
    (void)p;
    if (pname == GL_LINK_STATUS) *out = GL_TRUE;
}
void m_delete_program(GLuint p) {
    (void)p;
    g_mock_gl->deleted_programs++;
}
void m_use_program(GLuint p) { g_mock_gl->active_prog = p; }
GLint m_get_uniform_loc(GLuint p, const GLchar *name) {
    (void)p;
    if (strcmp(name, "u_color") == 0) return 1;
    if (strcmp(name, "u_swap_rb") == 0) return 2;
    if (strcmp(name, "u_force_opaque") == 0) return 3;
    return 4;
}
GLint m_get_attrib_loc(GLuint p, const GLchar *name) {
    (void)p;
    return strcmp(name, "a_pos") == 0 ? 0 : 1;
}
void m_uniform1i(GLint l, GLint v) {
    (void)l;
    (void)v;
}
void m_uniform1f(GLint l, GLfloat v) {
    if (l == 2) g_mock_gl->u_swap_rb = v;
    if (l == 3) g_mock_gl->u_force_opaque = v;
}
void m_uniform2f(GLint l, GLfloat v0, GLfloat v1) {
    (void)l;
    (void)v0;
    (void)v1;
}
void m_uniform4f(GLint l, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3) {
    if (l == 1) {
        g_mock_gl->u_color[0] = v0;
        g_mock_gl->u_color[1] = v1;
        g_mock_gl->u_color[2] = v2;
        g_mock_gl->u_color[3] = v3;
    }
}
void m_vertex_attrib_ptr(GLuint i, GLint s, GLenum t, GLboolean n, GLsizei st, const void *p) {
    (void)i;
    (void)s;
    (void)t;
    (void)n;
    (void)st;
    (void)p;
}
void m_enable_vaa(GLuint i) { (void)i; }
void m_disable_vaa(GLuint i) { (void)i; }
void m_draw_arrays(GLenum m, GLint f, GLsizei c) {
    (void)m;
    (void)f;
    (void)c;
    g_mock_gl->draw_calls++;
}
void m_gen_textures(GLsizei n, GLuint *t) {
    for (GLsizei i = 0; i < n; i++) t[i] = ++g_mock_gl->next_id;
}
void m_delete_textures(GLsizei n, const GLuint *t) {
    (void)t;
    g_mock_gl->deleted_textures += static_cast<GLuint>(n);
}
void m_bind_texture(GLenum tgt, GLuint t) {
    (void)tgt;
    g_mock_gl->bound_tex = t;
}
void m_tex_parameteri(GLenum tgt, GLenum pn, GLint param) {
    (void)tgt;
    if (pn == GL_TEXTURE_MAG_FILTER) g_mock_gl->mag_filter = param;
}
void m_pixel_storei(GLenum pn, GLint param) {
    (void)pn;
    (void)param;
}
void m_tex_image_2d(GLenum tgt, GLint lvl, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum fmt,
                    GLenum type, const void *px) {
    (void)tgt;
    (void)lvl;
    (void)ifmt;
    (void)b;
    (void)fmt;
    (void)type;
    g_mock_gl->tex_image_calls++;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    if (px && n <= 64) {
        memcpy(g_mock_gl->last_uploaded_px, px, n * sizeof(uint32_t));
    }
}
void m_tex_sub_image_2d(GLenum tgt, GLint lvl, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt,
                        GLenum type, const void *px) {
    (void)tgt;
    (void)lvl;
    (void)fmt;
    (void)type;
    g_mock_gl->tex_sub_calls++;
    g_mock_gl->last_sub_x = x;
    g_mock_gl->last_sub_y = y;
    g_mock_gl->last_sub_w = w;
    g_mock_gl->last_sub_h = h;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    if (px && n <= 64) {
        memcpy(g_mock_gl->last_uploaded_px, px, n * sizeof(uint32_t));
    }
}
void m_active_texture(GLenum t) { (void)t; }
const GLubyte *m_get_string(GLenum n) {
    (void)n;
    return reinterpret_cast<const GLubyte *>("mock");
}
void m_finish(void) {}

void test_mesa_dlopen_and_fallback() {
    comp::MesaApi mesa;
    assert(!mesa.load("/nonexistent-brisa-mesa-dir"));
    assert(mesa.load("build/mesa/lib"));
    assert(mesa.drm_mode_add_fb != nullptr);
    assert(mesa.gbm_create_device != nullptr);
    assert(mesa.egl_initialize != nullptr);
    assert(mesa.gl.draw_arrays != nullptr);
    mesa.unload();

    comp::GbmOutputManager mgr;
    assert(!mgr.init("/dev/null", nullptr, nullptr, 0, "build/mesa/lib"));
    assert(mgr.count() == 0);
    printf("[PASS] test_mesa_dlopen_and_fallback\n");
}

void test_gl_renderer_operations() {
    MockGlState st{};
    g_mock_gl = &st;

    comp::GlDispatch gl{
        m_viewport,     m_scissor,          m_enable,         m_disable,
        m_clear_color,  m_clear,            m_blend_func,     m_create_shader,
        m_shader_source, m_compile_shader,  m_get_shaderiv,   m_delete_shader,
        m_create_program, m_attach_shader,  m_link_program,   m_get_programiv,
        m_delete_program, m_use_program,    m_get_uniform_loc, m_get_attrib_loc,
        m_uniform1i,    m_uniform1f,        m_uniform2f,      m_uniform4f,
        m_vertex_attrib_ptr, m_enable_vaa,  m_disable_vaa,    m_draw_arrays,
        m_gen_textures, m_delete_textures,  m_bind_texture,   m_tex_parameteri,
        m_pixel_storei, m_tex_image_2d,     m_tex_sub_image_2d, m_active_texture,
        m_get_string,   m_finish,
    };

    comp::GlRenderer ren;
    assert(ren.init(&gl));
    ren.begin_frame(800, 600);
    assert(st.vp_w == 800 && st.vp_h == 600);

    ren.clear(gfx::Color::rgb(18, 28, 46));
    assert(st.clear_calls == 1);

    ren.fill_rect(gfx::Rect{10, 20, 100, 40}, gfx::Color{200, 100, 50, 128});
    assert(st.blend_enabled && st.blend_src == GL_ONE && st.blend_dst == GL_ONE_MINUS_SRC_ALPHA);
    assert(st.draw_calls == 1);
    assert(st.u_color[3] > 0.49f && st.u_color[3] < 0.51f);
    assert(st.u_color[0] < 0.45f); /* premultiplied */

    uint32_t pixels[4 * 4];
    for (int i = 0; i < 16; i++) pixels[i] = 0x80112233u;
    comp::SurfaceTexture tex =
        ren.upload_shm(nullptr, pixels, 4, 4, 16, comp::BufferFormat::Argb8888, nullptr);
    assert(tex != nullptr && st.tex_image_calls == 1);

    /* Partial damage upload with sub-rectangle row packing. */
    pixels[1 * 4 + 2] = 0xffaabbccu;
    gfx::Rect dmg{2, 1, 1, 1};
    assert(ren.upload_shm(tex, pixels, 4, 4, 16, comp::BufferFormat::Argb8888, &dmg) == tex);
    assert(st.tex_sub_calls == 1 && st.last_sub_x == 2 && st.last_sub_y == 1 &&
           st.last_sub_w == 1 && st.last_sub_h == 1 && st.last_uploaded_px[0] == 0xffaabbccu);

    /* Invalid upload leaves existing texture intact. */
    assert(ren.upload_shm(tex, pixels, 4, 4, 8, comp::BufferFormat::Argb8888, nullptr) == nullptr);

    /* 1:1 blit uses GL_NEAREST + bottom-left scissoring. */
    gfx::Rect clip{50, 100, 40, 20};
    ren.blit_texture_scaled(tex, gfx::Rect{0, 0, 4, 4}, gfx::Rect{50, 100, 4, 4}, &clip);
    assert(st.mag_filter == GL_NEAREST);
    assert(st.sc_x == 50 && st.sc_y == 600 - 120 && st.sc_w == 40 && st.sc_h == 20);
    assert(st.u_swap_rb > 0.5f && st.u_force_opaque < 0.5f);

    /* Scaled blit uses GL_LINEAR. */
    ren.blit_texture_scaled(tex, gfx::Rect{0, 0, 4, 4}, gfx::Rect{50, 100, 8, 8}, nullptr);
    assert(st.mag_filter == GL_LINEAR);

    /* XRGB8888 forces opaque alpha and disables blending. */
    comp::SurfaceTexture xtex =
        ren.upload_shm(nullptr, pixels, 4, 4, 16, comp::BufferFormat::Xrgb8888, nullptr);
    ren.blit_texture(xtex, 10, 10, nullptr);
    assert(!st.blend_enabled && st.u_force_opaque > 0.5f);

    /* Cursor draws premultiplied pixels and caches across moves. */
    gfx::Cursor cur(800, 600);
    gfx::CursorSprite sp{};
    sp.width = 2;
    sp.height = 2;
    sp.pixels[0] = 0x80ff0000u; /* straight alpha 50% red -> premul 0x80800000 */
    sp.pixels[1] = 0xff00ff00u;
    sp.pixels[2] = 0x00000000u;
    sp.pixels[3] = 0xffffffffu;
    cur.set_sprite(sp);
    cur.move_to(100, 100);
    cur.set_visible(true);
    GLuint before_ti = st.tex_image_calls;
    ren.draw_cursor(cur, nullptr);
    assert(st.tex_image_calls == before_ti + 1);
    assert((st.last_uploaded_px[0] & 0xff000000u) == 0x80000000u);
    assert(((st.last_uploaded_px[0] >> 16) & 0xffu) == 0x80u);
    cur.move_to(120, 140);
    ren.draw_cursor(cur, nullptr);
    assert(st.tex_image_calls == before_ti + 1); /* cached */

    ren.destroy_texture(tex);
    ren.destroy_texture(xtex);
    ren.destroy();
    assert(st.deleted_textures == 3 && st.deleted_programs == 2);
    g_mock_gl = nullptr;
    printf("[PASS] test_gl_renderer_operations\n");
}

struct DmabufMockCtx {
    comp::HeadlessOutput headless;
    comp::Output base;
    uint32_t import_count;
    uint32_t last_fourcc;
    int32_t last_w;
    int32_t last_h;
    uint8_t last_first_byte;
};

comp::SurfaceTexture dmabuf_mock_import(void *ctx, comp::SurfaceTexture existing,
                                        const comp::DmabufParams &params,
                                        comp::BufferFormat *out_fmt) {
    auto *m = static_cast<DmabufMockCtx *>(ctx);
    m->import_count++;
    m->last_fourcc = params.format;
    m->last_w = params.width;
    m->last_h = params.height;
    uint8_t b = 0;
    if (params.fds[0] >= 0 && pread(params.fds[0], &b, 1, params.offsets[0]) == 1) {
        m->last_first_byte = b;
    }
    uint32_t buf[64 * 64];
    for (int i = 0; i < params.width * params.height && i < 64 * 64; i++) {
        buf[i] = 0xff228844u;
    }
    comp::BufferFormat fmt =
        (params.format == 0x34325258u) ? comp::BufferFormat::Xrgb8888 : comp::BufferFormat::Argb8888;
    if (out_fmt) *out_fmt = fmt;
    return m->base.upload_shm(existing, buf, params.width, params.height,
                              static_cast<uint32_t>(params.width) * 4u, fmt, nullptr);
}

struct DmabufClientState {
    struct wl_compositor *compositor;
    struct zwp_linux_dmabuf_v1 *dmabuf;
    struct xdg_wm_base *wm_base;
    struct wl_buffer *created_buf;
    int formats_seen;
    int modifiers_seen;
    int created;
    int failed;
    int released1;
    int configured;
};

void db_fmt(void *d, struct zwp_linux_dmabuf_v1 *dm, uint32_t f) {
    (void)dm;
    (void)f;
    static_cast<DmabufClientState *>(d)->formats_seen++;
}
void db_mod(void *d, struct zwp_linux_dmabuf_v1 *dm, uint32_t f, uint32_t mh, uint32_t ml) {
    (void)dm;
    (void)f;
    (void)mh;
    (void)ml;
    static_cast<DmabufClientState *>(d)->modifiers_seen++;
}
const struct zwp_linux_dmabuf_v1_listener db_mgr_listener = {db_fmt, db_mod};

void db_created(void *d, struct zwp_linux_buffer_params_v1 *p, struct wl_buffer *buf) {
    (void)p;
    auto *s = static_cast<DmabufClientState *>(d);
    s->created_buf = buf;
    s->created++;
}
void db_failed(void *d, struct zwp_linux_buffer_params_v1 *p) {
    (void)p;
    static_cast<DmabufClientState *>(d)->failed++;
}
const struct zwp_linux_buffer_params_v1_listener db_params_listener = {db_created, db_failed};

void db_buf_rel(void *d, struct wl_buffer *b) {
    (void)b;
    static_cast<DmabufClientState *>(d)->released1++;
}
const struct wl_buffer_listener db_buf_listener = {db_buf_rel};

void db_reg_global(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    auto *s = static_cast<DmabufClientState *>(d);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        s->compositor = static_cast<struct wl_compositor *>(
            wl_registry_bind(r, name, &wl_compositor_interface, ver < 4u ? ver : 4u));
    } else if (strcmp(iface, zwp_linux_dmabuf_v1_interface.name) == 0) {
        s->dmabuf = static_cast<struct zwp_linux_dmabuf_v1 *>(
            wl_registry_bind(r, name, &zwp_linux_dmabuf_v1_interface, ver < 3u ? ver : 3u));
        zwp_linux_dmabuf_v1_add_listener(s->dmabuf, &db_mgr_listener, s);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        s->wm_base = static_cast<struct xdg_wm_base *>(
            wl_registry_bind(r, name, &xdg_wm_base_interface, ver < 6u ? ver : 6u));
        xdg_wm_base_add_listener(s->wm_base, &xt_wm_listener, s);
    }
}
void db_reg_rem(void *d, struct wl_registry *r, uint32_t n) {
    (void)d;
    (void)r;
    (void)n;
}
const struct wl_registry_listener db_reg_listener = {db_reg_global, db_reg_rem};

void db_xdg_cfg(void *d, struct xdg_surface *xs, uint32_t ser) {
    xdg_surface_ack_configure(xs, ser);
    static_cast<DmabufClientState *>(d)->configured++;
}
const struct xdg_surface_listener db_xdg_listener = {db_xdg_cfg};

void test_linux_dmabuf_protocol() {
    char tmp_dir[] = "/tmp/brisa-comp-dma-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    DmabufMockCtx mock{};
    assert(mock.headless.init(320, 240, 60, "DMA-1"));
    mock.base = mock.headless.output();

    comp::OutputBackend ops = {
        [](void *c) { return static_cast<DmabufMockCtx *>(c)->base.begin_frame(); },
        [](void *c, gfx::Color col) { static_cast<DmabufMockCtx *>(c)->base.clear(col); },
        [](void *c, gfx::Rect r, gfx::Color col) {
            static_cast<DmabufMockCtx *>(c)->base.fill_rect(r, col);
        },
        [](void *c, comp::SurfaceTexture ex, const void *px, int32_t w, int32_t h, uint32_t st,
           comp::BufferFormat fmt, const gfx::Rect *dmg) {
            return static_cast<DmabufMockCtx *>(c)->base.upload_shm(ex, px, w, h, st, fmt, dmg);
        },
        [](void *c, comp::SurfaceTexture t) {
            static_cast<DmabufMockCtx *>(c)->base.destroy_texture(t);
        },
        [](void *c, comp::SurfaceTexture t, int32_t x, int32_t y, const gfx::Rect *cl) {
            static_cast<DmabufMockCtx *>(c)->base.blit_texture(t, x, y, cl);
        },
        [](void *c, comp::SurfaceTexture t, gfx::Rect sr, gfx::Rect dr, const gfx::Rect *cl) {
            static_cast<DmabufMockCtx *>(c)->base.blit_texture_scaled(t, sr, dr, cl);
        },
        [](void *c, const gfx::Cursor &cur, const gfx::Rect *cl) {
            static_cast<DmabufMockCtx *>(c)->base.draw_cursor(cur, cl);
        },
        [](void *c, const gfx::Rect *d, size_t n, bool *fp) {
            return static_cast<DmabufMockCtx *>(c)->base.present(d, n, fp);
        },
        [](void *c) { return static_cast<DmabufMockCtx *>(c)->base.handle_page_flip(); },
        [](void *c) { return static_cast<DmabufMockCtx *>(c)->base.handle_hotplug(); },
        [](void *c) { return static_cast<DmabufMockCtx *>(c)->base.drm_fd(); },
        [](void *c) { return static_cast<DmabufMockCtx *>(c)->base.hotplug_fd(); },
        [](void *c) { return static_cast<DmabufMockCtx *>(c)->base.info(); },
        [](void *c, gfx::Cursor *cur, gfx::CursorMode m) {
            return static_cast<DmabufMockCtx *>(c)->base.attach_cursor(cur, m);
        },
        [](void *c, gfx::Cursor *cur) {
            static_cast<DmabufMockCtx *>(c)->base.detach_cursor(cur);
        },
        [](void *c) { static_cast<DmabufMockCtx *>(c)->base.suspend(); },
        [](void *c) { return static_cast<DmabufMockCtx *>(c)->base.resume(); },
        dmabuf_mock_import,
        nullptr,
    };

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-dma";
    cfg.cursor_mode = gfx::CursorMode::Software;
    comp::Compositor compositor;
    assert(compositor.init(comp::Output(&ops, &mock), cfg));

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        struct wl_display *dpy = wl_display_connect("wayland-dma");
        if (!dpy) _exit(10);
        DmabufClientState s{};
        struct wl_registry *reg = wl_display_get_registry(dpy);
        wl_registry_add_listener(reg, &db_reg_listener, &s);
        wl_display_roundtrip(dpy);
        wl_display_roundtrip(dpy);
        if (!s.compositor || !s.dmabuf || !s.wm_base || s.formats_seen < 2 ||
            s.modifiers_seen < 4) {
            _exit(11);
        }

        struct wl_surface *ws = wl_compositor_create_surface(s.compositor);
        struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(s.wm_base, ws);
        xdg_surface_add_listener(xs, &db_xdg_listener, &s);
        struct xdg_toplevel *tl = xdg_surface_get_toplevel(xs);
        wl_surface_commit(ws);
        while (s.configured == 0) wl_display_dispatch(dpy);

        int fd1 = memfd_create("db1", MFD_CLOEXEC);
        int fd2 = memfd_create("db2", MFD_CLOEXEC);
        uint8_t b1 = 0x5au;
        uint8_t b2 = 0xa5u;
        if (ftruncate(fd1, 32 * 32 * 4) != 0 || pwrite(fd1, &b1, 1, 0) != 1 ||
            ftruncate(fd2, 32 * 32 * 4) != 0 || pwrite(fd2, &b2, 1, 0) != 1) {
            _exit(12);
        }

        struct zwp_linux_buffer_params_v1 *p1 = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
        zwp_linux_buffer_params_v1_add(p1, fd1, 0, 0, 32 * 4, 0, 0);
        zwp_linux_buffer_params_v1_add_listener(p1, &db_params_listener, &s);
        zwp_linux_buffer_params_v1_create(p1, 32, 32, 0x34325241u, 0);
        while (s.created < 1) wl_display_dispatch(dpy);
        struct wl_buffer *buf1 = s.created_buf;
        wl_buffer_add_listener(buf1, &db_buf_listener, &s);
        zwp_linux_buffer_params_v1_destroy(p1);
        close(fd1);

        wl_surface_attach(ws, buf1, 0, 0);
        wl_surface_commit(ws);
        wl_display_roundtrip(dpy);

        /* Commit second dmabuf buffer -> first wl_buffer must be released. */
        struct zwp_linux_buffer_params_v1 *p2 = zwp_linux_dmabuf_v1_create_params(s.dmabuf);
        zwp_linux_buffer_params_v1_add(p2, fd2, 0, 0, 32 * 4, 0, 0);
        zwp_linux_buffer_params_v1_add_listener(p2, &db_params_listener, &s);
        zwp_linux_buffer_params_v1_create(p2, 32, 32, 0x34325258u, 0);
        while (s.created < 2) wl_display_dispatch(dpy);
        struct wl_buffer *buf2 = s.created_buf;
        zwp_linux_buffer_params_v1_destroy(p2);
        close(fd2);

        wl_surface_attach(ws, buf2, 0, 0);
        wl_surface_commit(ws);
        while (s.released1 < 1) wl_display_dispatch(dpy);

        wl_buffer_destroy(buf1);
        wl_buffer_destroy(buf2);
        xdg_toplevel_destroy(tl);
        xdg_surface_destroy(xs);
        wl_surface_destroy(ws);
        xdg_wm_base_destroy(s.wm_base);
        zwp_linux_dmabuf_v1_destroy(s.dmabuf);
        wl_compositor_destroy(s.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        _exit(0);
    }

    assert(pump_until_exit(compositor, pid) == 0);
    assert(mock.import_count == 2);
    assert(mock.last_w == 32 && mock.last_h == 32);
    assert(mock.last_fourcc == 0x34325258u);
    assert(mock.last_first_byte == 0xa5u);

    compositor.destroy();
    mock.headless.destroy();
    rmdir(tmp_dir);
    printf("[PASS] test_linux_dmabuf_protocol\n");
}

void ctl_send_line(const char *sock_path, const char *cmd, char *out_buf, size_t out_cap) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    assert(fd >= 0);
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    assert(strlen(sock_path) < sizeof(addr.sun_path));
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    assert(connect(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) == 0);
    size_t len = strlen(cmd);
    assert(send(fd, cmd, len, 0) == static_cast<ssize_t>(len));
    ssize_t n = recv(fd, out_buf, out_cap - 1, 0);
    assert(n > 0);
    out_buf[n] = '\0';
    close(fd);
}

void test_compositor_ctl_socket() {
    char tmp_dir[] = "/tmp/brisa-comp-ctl-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput h1, h2;
    assert(h1.init(1280, 800, 60, "OUT-1"));
    assert(h2.init(800, 600, 60, "OUT-2"));

    comp::CompositorConfig cfg{};
    cfg.open_evdev = false;
    cfg.install_signals = false;
    cfg.keymap_name = "share/keymaps/us.map";

    comp::Compositor compositor;
    assert(compositor.init(h1.output(), cfg, 0, 0, comp::SCALE_100));
    assert(compositor.add_output(h2.output(), 1280, 0, comp::SCALE_100) == 2);
    assert(compositor.ctl_socket_path()[0] != '\0');

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        char resp[256];
        ctl_send_line(compositor.ctl_socket_path(), "SET_OUTPUT_SCALE OUT-1 150\n", resp,
                      sizeof(resp));
        assert(strncmp(resp, "OK scale=150", 12) == 0);

        ctl_send_line(compositor.ctl_socket_path(), "SET_OUTPUT_POS OUT-2 1600 100\n", resp,
                      sizeof(resp));
        assert(strncmp(resp, "OK pos=1600,100", 15) == 0);

        ctl_send_line(compositor.ctl_socket_path(), "SET_KEYMAP es\n", resp, sizeof(resp));
        assert(strncmp(resp, "OK keymap=", 10) == 0);

        ctl_send_line(compositor.ctl_socket_path(), "SET_REPEAT 35 280\n", resp, sizeof(resp));
        assert(strncmp(resp, "OK repeat=35,280", 16) == 0);

        ctl_send_line(compositor.ctl_socket_path(), "GET_STATE\n", resp, sizeof(resp));
        assert(strstr(resp, "repeat=35,280") != nullptr);
        _exit(0);
    }

    assert(pump_until_exit(compositor, pid) == 0);
    assert(compositor.output_layout(0).scale_120 == comp::SCALE_150);
    assert(compositor.output_layout(1).x == 1600 && compositor.output_layout(1).y == 100);
    assert(compositor.repeat_rate() == 35 && compositor.repeat_delay() == 280);
    assert(strstr(compositor.keymap_name(), "es") != nullptr);

    compositor.destroy();
    h2.destroy();
    h1.destroy();
    rmdir(tmp_dir);
    printf("[PASS] test_compositor_ctl_socket\n");
}

} // namespace

int main() {
    test_region_algebra();
    test_xkb_keymap_generation();
    test_xkb_keymap_with_libxkbcommon();
    test_output_mode_spec_parser();
    test_hidpi_scale_parser();
    test_popup_geometry_solver();
    test_compositor_lifecycle_clients_and_input();
    test_shm_buffers_alpha_damage_and_resize();
    test_shm_errors_and_sigbus_resilience();
    test_composition_stacking_alpha_damage_and_idle();
    test_input_routing_focus_click_and_repeat();
    test_xdg_wm_move_resize_maximize_minimize_close_and_decorations();
    test_fullscreen_restore_maximized_and_snapped();
    test_multi_monitor_arrangement_modes_and_routing();
    test_hidpi_per_monitor_scaling_fractional_and_viewporter();
    test_xdg_popups_menus_submenus_tooltips_and_grabs();
    test_client_crash_resilience();
    test_compositor_crash_restart_keeper();
    test_vt_shortcuts_and_session_suspend_resume();
    test_third_party_havoc_client();
    test_custom_socket_name();
    test_mesa_dlopen_and_fallback();
    test_gl_renderer_operations();
    test_linux_dmabuf_protocol();
    test_compositor_ctl_socket();
    printf("[OK] all compositor unit tests passed\n");
    return 0;
}
