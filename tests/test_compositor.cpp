#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "compositor.hpp"
#include "output.hpp"
#include "region.hpp"

#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-client.h>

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
    int fd = memfd_create("winlinux-test-shm", MFD_CLOEXEC);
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
        if (!probe.has_argb8888 || !probe.has_xrgb8888 || strcmp(probe.make, "WinLinux") != 0 ||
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
    char tmp_dir[] = "/tmp/winlinux-comp-shm-XXXXXX";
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
    char tmp_dir[] = "/tmp/winlinux-comp-err-XXXXXX";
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
    char tmp_dir[] = "/tmp/winlinux-comp-dmg-XXXXXX";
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

} // namespace

int main() {
    test_region_algebra();
    test_compositor_lifecycle_clients_and_input();
    test_shm_buffers_alpha_damage_and_resize();
    test_shm_errors_and_sigbus_resilience();
    test_composition_stacking_alpha_damage_and_idle();
    test_custom_socket_name();
    printf("[OK] all compositor unit tests passed\n");
    return 0;
}
