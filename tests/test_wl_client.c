#define _GNU_SOURCE

#include <errno.h>
#include <fractional-scale-v1-client-protocol.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <viewporter-client-protocol.h>
#include <wayland-client.h>
#include <xdg-decoration-unstable-v1-client-protocol.h>
#include <xdg-output-unstable-v1-client-protocol.h>
#include <xdg-shell-client-protocol.h>

static volatile sig_atomic_t stop_requested = 0;

static void on_stop_signal(int sig) {
    (void)sig;
    stop_requested = 1;
}

struct client_state {
    struct wl_compositor *compositor;
    struct wl_output *output;
    struct zxdg_output_manager_v1 *xdg_out_mgr;
    struct zxdg_output_v1 *xdg_out;
    struct wp_viewporter *viewporter;
    struct wp_fractional_scale_manager_v1 *frac_mgr;
    struct wp_fractional_scale_v1 *frac_scale;
    uint32_t pref_scale_120;
    int output_count;
    int32_t xdg_out_x;
    int32_t xdg_out_y;
    int32_t xdg_out_w;
    int32_t xdg_out_h;
    struct wl_shm *shm;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct xdg_surface *xdg_surf;
    struct xdg_toplevel *xdg_toplevel;
    struct zxdg_toplevel_decoration_v1 *xdg_deco;
    struct wl_surface *popup_surf;
    struct xdg_surface *popup_xdg;
    struct xdg_popup *xdg_popup;
    struct wl_shm_pool *popup_pool;
    struct wl_buffer *popup_buf;
    int popup_shm_fd;
    void *popup_shm_map;
    size_t popup_shm_size;
    int popup_configured;
    int32_t popup_x;
    int32_t popup_y;
    int32_t popup_w;
    int32_t popup_h;
    uint32_t seat_caps;
    char seat_name[32];
    int has_argb8888;
    int has_xrgb8888;
    int32_t width;
    int32_t height;
    int32_t refresh_mhz;
    int32_t scale;
    int done_count;
    int frame_cb_fired;
    int buffer_released;
    int log_input;
    const char *label;
    uint32_t keymap_size;
    int32_t repeat_rate;
    int32_t repeat_delay;
    int xdg_configured;
    uint32_t xdg_configure_serial;
    int32_t xdg_cfg_w;
    int32_t xdg_cfg_h;
    uint32_t xdg_deco_mode;
    int xdg_closed;
    char make[64];
    char model[64];
    char name[64];
};

static void on_geometry(void *data, struct wl_output *out, int32_t x, int32_t y, int32_t phys_w,
                        int32_t phys_h, int32_t subpixel, const char *make, const char *model,
                        int32_t transform) {
    (void)out;
    (void)x;
    (void)y;
    (void)phys_w;
    (void)phys_h;
    (void)subpixel;
    (void)transform;
    struct client_state *st = (struct client_state *)data;
    snprintf(st->make, sizeof(st->make), "%s", make ? make : "");
    snprintf(st->model, sizeof(st->model), "%s", model ? model : "");
}

static void on_mode(void *data, struct wl_output *out, uint32_t flags, int32_t w, int32_t h,
                    int32_t refresh) {
    (void)out;
    (void)flags;
    struct client_state *st = (struct client_state *)data;
    st->width = w;
    st->height = h;
    st->refresh_mhz = refresh;
}

static void on_done(void *data, struct wl_output *out) {
    (void)out;
    struct client_state *st = (struct client_state *)data;
    st->done_count++;
}

static void on_scale(void *data, struct wl_output *out, int32_t factor) {
    (void)out;
    struct client_state *st = (struct client_state *)data;
    st->scale = factor;
}

static void on_name(void *data, struct wl_output *out, const char *name) {
    (void)out;
    struct client_state *st = (struct client_state *)data;
    snprintf(st->name, sizeof(st->name), "%s", name ? name : "");
}

static void on_description(void *data, struct wl_output *out, const char *desc) {
    (void)data;
    (void)out;
    (void)desc;
}

static const struct wl_output_listener output_listener = {
    .geometry = on_geometry,
    .mode = on_mode,
    .done = on_done,
    .scale = on_scale,
    .name = on_name,
    .description = on_description,
};

static void on_shm_format(void *data, struct wl_shm *shm, uint32_t format) {
    (void)shm;
    struct client_state *st = (struct client_state *)data;
    if (format == WL_SHM_FORMAT_ARGB8888) {
        st->has_argb8888 = 1;
    } else if (format == WL_SHM_FORMAT_XRGB8888) {
        st->has_xrgb8888 = 1;
    }
}

static const struct wl_shm_listener shm_listener = {
    .format = on_shm_format,
};

static void on_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms) {
    (void)time_ms;
    struct client_state *st = (struct client_state *)data;
    st->frame_cb_fired++;
    wl_callback_destroy(cb);
}

static const struct wl_callback_listener frame_listener = {
    .done = on_frame_done,
};

static void on_buffer_release(void *data, struct wl_buffer *buf) {
    (void)buf;
    struct client_state *st = (struct client_state *)data;
    st->buffer_released++;
}

static const struct wl_buffer_listener buffer_listener = {
    .release = on_buffer_release,
};

static void on_pointer_enter(void *data, struct wl_pointer *ptr, uint32_t serial,
                             struct wl_surface *surf, wl_fixed_t sx, wl_fixed_t sy) {
    (void)ptr;
    (void)serial;
    (void)surf;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] ptr_enter %d,%d\n", st->label, wl_fixed_to_int(sx), wl_fixed_to_int(sy));
        fflush(stdout);
    }
}

static void on_pointer_leave(void *data, struct wl_pointer *ptr, uint32_t serial,
                             struct wl_surface *surf) {
    (void)ptr;
    (void)serial;
    (void)surf;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] ptr_leave\n", st->label);
        fflush(stdout);
    }
}

static void on_pointer_motion(void *data, struct wl_pointer *ptr, uint32_t time, wl_fixed_t sx,
                              wl_fixed_t sy) {
    (void)ptr;
    (void)time;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] ptr_motion %d,%d\n", st->label, wl_fixed_to_int(sx),
               wl_fixed_to_int(sy));
        fflush(stdout);
    }
}

static void on_pointer_button(void *data, struct wl_pointer *ptr, uint32_t serial, uint32_t time,
                              uint32_t button, uint32_t state) {
    (void)ptr;
    (void)serial;
    (void)time;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] ptr_button %u %u\n", st->label, button, state);
        fflush(stdout);
    }
}

static void on_pointer_axis(void *data, struct wl_pointer *ptr, uint32_t time, uint32_t axis,
                            wl_fixed_t value) {
    (void)data;
    (void)ptr;
    (void)time;
    (void)axis;
    (void)value;
}

static void on_pointer_frame(void *data, struct wl_pointer *ptr) {
    (void)data;
    (void)ptr;
}

static void on_pointer_axis_source(void *data, struct wl_pointer *ptr, uint32_t axis_source) {
    (void)data;
    (void)ptr;
    (void)axis_source;
}

static void on_pointer_axis_stop(void *data, struct wl_pointer *ptr, uint32_t time, uint32_t axis) {
    (void)data;
    (void)ptr;
    (void)time;
    (void)axis;
}

static void on_pointer_axis_discrete(void *data, struct wl_pointer *ptr, uint32_t axis,
                                     int32_t discrete) {
    (void)data;
    (void)ptr;
    (void)axis;
    (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = on_pointer_enter,
    .leave = on_pointer_leave,
    .motion = on_pointer_motion,
    .button = on_pointer_button,
    .axis = on_pointer_axis,
    .frame = on_pointer_frame,
    .axis_source = on_pointer_axis_source,
    .axis_stop = on_pointer_axis_stop,
    .axis_discrete = on_pointer_axis_discrete,
};

static void on_kbd_keymap(void *data, struct wl_keyboard *kbd, uint32_t format, int32_t fd,
                          uint32_t size) {
    (void)kbd;
    struct client_state *st = (struct client_state *)data;
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        st->keymap_size = size;
    }
    if (fd >= 0) {
        close(fd);
    }
}

static void on_kbd_enter(void *data, struct wl_keyboard *kbd, uint32_t serial,
                         struct wl_surface *surf, struct wl_array *keys) {
    (void)kbd;
    (void)serial;
    (void)surf;
    (void)keys;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] kbd_enter\n", st->label);
        fflush(stdout);
    }
}

static void on_kbd_leave(void *data, struct wl_keyboard *kbd, uint32_t serial,
                         struct wl_surface *surf) {
    (void)kbd;
    (void)serial;
    (void)surf;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] kbd_leave\n", st->label);
        fflush(stdout);
    }
}

static void on_kbd_key(void *data, struct wl_keyboard *kbd, uint32_t serial, uint32_t time,
                       uint32_t key, uint32_t state) {
    (void)kbd;
    (void)serial;
    (void)time;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] kbd_key %u %u\n", st->label, key, state);
        fflush(stdout);
    }
}

static void on_kbd_modifiers(void *data, struct wl_keyboard *kbd, uint32_t serial,
                             uint32_t depressed, uint32_t latched, uint32_t locked,
                             uint32_t group) {
    (void)kbd;
    (void)serial;
    (void)latched;
    (void)group;
    struct client_state *st = (struct client_state *)data;
    if (st->log_input) {
        printf("[INPUT:%s] kbd_mods %u %u\n", st->label, depressed, locked);
        fflush(stdout);
    }
}

static void on_kbd_repeat_info(void *data, struct wl_keyboard *kbd, int32_t rate, int32_t delay) {
    (void)kbd;
    struct client_state *st = (struct client_state *)data;
    st->repeat_rate = rate;
    st->repeat_delay = delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = on_kbd_keymap,
    .enter = on_kbd_enter,
    .leave = on_kbd_leave,
    .key = on_kbd_key,
    .modifiers = on_kbd_modifiers,
    .repeat_info = on_kbd_repeat_info,
};

static void on_seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    struct client_state *st = (struct client_state *)data;
    st->seat_caps = caps;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) != 0 && !st->pointer) {
        st->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(st->pointer, &pointer_listener, st);
    }
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0 && !st->keyboard) {
        st->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(st->keyboard, &keyboard_listener, st);
    }
}

static void on_seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)seat;
    struct client_state *st = (struct client_state *)data;
    snprintf(st->seat_name, sizeof(st->seat_name), "%s", name ? name : "");
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = on_seat_capabilities,
    .name = on_seat_name,
};

static void on_wm_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = on_wm_ping,
};

static void on_xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    struct client_state *st = (struct client_state *)data;
    st->xdg_configure_serial = serial;
    st->xdg_configured++;
    xdg_surface_ack_configure(xs, serial);
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = on_xdg_surface_configure,
};

static void on_xdg_toplevel_configure(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h,
                                      struct wl_array *states) {
    (void)tl;
    (void)states;
    struct client_state *st = (struct client_state *)data;
    st->xdg_cfg_w = w;
    st->xdg_cfg_h = h;
}

static void on_xdg_toplevel_close(void *data, struct xdg_toplevel *tl) {
    (void)tl;
    struct client_state *st = (struct client_state *)data;
    st->xdg_closed = 1;
    stop_requested = 1;
    if (st->log_input) {
        printf("[XDG:%s] close\n", st->label);
        fflush(stdout);
    }
}

static void on_xdg_toplevel_configure_bounds(void *data, struct xdg_toplevel *tl, int32_t w,
                                             int32_t h) {
    (void)data;
    (void)tl;
    (void)w;
    (void)h;
}

static void on_xdg_toplevel_wm_caps(void *data, struct xdg_toplevel *tl, struct wl_array *caps) {
    (void)data;
    (void)tl;
    (void)caps;
}

static const struct xdg_toplevel_listener xdg_toplevel_listener = {
    .configure = on_xdg_toplevel_configure,
    .close = on_xdg_toplevel_close,
    .configure_bounds = on_xdg_toplevel_configure_bounds,
    .wm_capabilities = on_xdg_toplevel_wm_caps,
};

static void on_popup_xdg_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    struct client_state *st = (struct client_state *)data;
    xdg_surface_ack_configure(xs, serial);
    st->popup_configured++;
}

static const struct xdg_surface_listener popup_xdg_listener = {
    .configure = on_popup_xdg_configure,
};

static void on_xdg_popup_configure(void *data, struct xdg_popup *pop, int32_t x, int32_t y,
                                   int32_t w, int32_t h) {
    (void)pop;
    struct client_state *st = (struct client_state *)data;
    st->popup_x = x;
    st->popup_y = y;
    st->popup_w = w;
    st->popup_h = h;
}

static void on_xdg_popup_done(void *data, struct xdg_popup *pop) {
    (void)data;
    (void)pop;
}

static void on_xdg_popup_repositioned(void *data, struct xdg_popup *pop, uint32_t token) {
    (void)data;
    (void)pop;
    (void)token;
}

static const struct xdg_popup_listener xdg_popup_listener = {
    .configure = on_xdg_popup_configure,
    .popup_done = on_xdg_popup_done,
    .repositioned = on_xdg_popup_repositioned,
};

static void on_xdg_deco_configure(void *data, struct zxdg_toplevel_decoration_v1 *dec,
                                  uint32_t mode) {
    (void)dec;
    struct client_state *st = (struct client_state *)data;
    st->xdg_deco_mode = mode;
}

static const struct zxdg_toplevel_decoration_v1_listener xdg_deco_listener = {
    .configure = on_xdg_deco_configure,
};

static void on_xdg_out_pos(void *data, struct zxdg_output_v1 *xo, int32_t x, int32_t y) {
    (void)xo;
    struct client_state *st = (struct client_state *)data;
    st->xdg_out_x = x;
    st->xdg_out_y = y;
}

static void on_xdg_out_size(void *data, struct zxdg_output_v1 *xo, int32_t w, int32_t h) {
    (void)xo;
    struct client_state *st = (struct client_state *)data;
    st->xdg_out_w = w;
    st->xdg_out_h = h;
}

static void on_xdg_out_done(void *data, struct zxdg_output_v1 *xo) {
    (void)data;
    (void)xo;
}

static void on_xdg_out_name(void *data, struct zxdg_output_v1 *xo, const char *name) {
    (void)data;
    (void)xo;
    (void)name;
}

static void on_xdg_out_desc(void *data, struct zxdg_output_v1 *xo, const char *desc) {
    (void)data;
    (void)xo;
    (void)desc;
}

static const struct zxdg_output_v1_listener xdg_out_listener = {
    .logical_position = on_xdg_out_pos,
    .logical_size = on_xdg_out_size,
    .done = on_xdg_out_done,
    .name = on_xdg_out_name,
    .description = on_xdg_out_desc,
};

static void on_frac_preferred_scale(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale) {
    (void)fs;
    struct client_state *st = (struct client_state *)data;
    st->pref_scale_120 = scale;
}

static const struct wp_fractional_scale_v1_listener frac_scale_listener = {
    .preferred_scale = on_frac_preferred_scale,
};

static void on_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                      uint32_t version) {
    struct client_state *st = (struct client_state *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4u ? version : 4u;
        st->compositor =
            (struct wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, v);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        st->output_count++;
        if (!st->output) {
            uint32_t v = version < 4u ? version : 4u;
            st->output = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, v);
            wl_output_add_listener(st->output, &output_listener, st);
        }
    } else if (strcmp(iface, zxdg_output_manager_v1_interface.name) == 0) {
        uint32_t v = version < 3u ? version : 3u;
        st->xdg_out_mgr = (struct zxdg_output_manager_v1 *)wl_registry_bind(
            reg, name, &zxdg_output_manager_v1_interface, v);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        st->viewporter =
            (struct wp_viewporter *)wl_registry_bind(reg, name, &wp_viewporter_interface, 1u);
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        st->frac_mgr = (struct wp_fractional_scale_manager_v1 *)wl_registry_bind(
            reg, name, &wp_fractional_scale_manager_v1_interface, 1u);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        uint32_t v = version < 1u ? version : 1u;
        st->shm = (struct wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, v);
        wl_shm_add_listener(st->shm, &shm_listener, st);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        uint32_t v = version < 7u ? version : 7u;
        st->seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, v);
        wl_seat_add_listener(st->seat, &seat_listener, st);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        uint32_t v = version < 6u ? version : 6u;
        st->wm_base = (struct xdg_wm_base *)wl_registry_bind(reg, name, &xdg_wm_base_interface, v);
        xdg_wm_base_add_listener(st->wm_base, &wm_base_listener, st);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        st->deco_mgr = (struct zxdg_decoration_manager_v1 *)wl_registry_bind(
            reg, name, &zxdg_decoration_manager_v1_interface, 1u);
    }
}

static void on_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = on_global,
    .global_remove = on_global_remove,
};

static int parse_hex_u32(const char *s, uint32_t max_val, uint32_t *out) {
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 16);
    if (!end || *end != '\0' || v > max_val) {
        return -1;
    }
    *out = (uint32_t)v;
    return 0;
}

static int parse_size_arg(const char *s, int32_t *out_w, int32_t *out_h) {
    char *sep = NULL;
    long w = strtol(s, &sep, 10);
    if (!sep || (*sep != 'x' && *sep != 'X') || w <= 0 || w > 4096) {
        return -1;
    }
    char *end = NULL;
    long h = strtol(sep + 1, &end, 10);
    if (!end || *end != '\0' || h <= 0 || h > 4096) {
        return -1;
    }
    *out_w = (int32_t)w;
    *out_h = (int32_t)h;
    return 0;
}

static uint32_t div255_round(uint32_t x) {
    return (x + 128u + ((x + 128u) >> 8)) >> 8;
}

int main(int argc, char **argv) {
    const char *socket_name = NULL;
    const char *label = "c";
    const char *title = NULL;
    int crash_mode = 0;
    int hold_mode = 0;
    int force_argb = 0;
    int log_input = 0;
    int use_xdg = 0;
    int use_csd = 0;
    int use_popup = 0;
    int32_t buf_w = 160;
    int32_t buf_h = 120;
    uint32_t rgb = 0x208040u;
    uint32_t alpha = 0xffu;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            socket_name = argv[++i];
        } else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
            label = argv[++i];
        } else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
            title = argv[++i];
            use_xdg = 1;
        } else if (strcmp(argv[i], "--xdg") == 0) {
            use_xdg = 1;
        } else if (strcmp(argv[i], "--csd") == 0) {
            use_xdg = 1;
            use_csd = 1;
        } else if (strcmp(argv[i], "--popup") == 0) {
            use_xdg = 1;
            use_popup = 1;
        } else if (strcmp(argv[i], "--log-input") == 0) {
            log_input = 1;
        } else if (strcmp(argv[i], "--crash") == 0) {
            crash_mode = 1;
        } else if (strcmp(argv[i], "--hold") == 0) {
            hold_mode = 1;
        } else if (strcmp(argv[i], "--argb") == 0) {
            force_argb = 1;
        } else if (strcmp(argv[i], "--color") == 0 && i + 1 < argc) {
            if (parse_hex_u32(argv[++i], 0xffffffu, &rgb) < 0) {
                printf("[ERR] wl_client: invalid color '%s'\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "--alpha") == 0 && i + 1 < argc) {
            if (parse_hex_u32(argv[++i], 0xffu, &alpha) < 0) {
                printf("[ERR] wl_client: invalid alpha '%s'\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
            if (parse_size_arg(argv[++i], &buf_w, &buf_h) < 0) {
                printf("[ERR] wl_client: invalid size '%s'\n", argv[i]);
                return 1;
            }
        } else {
            printf("Usage: test_wl_client [-s SOCKET] [--label NAME] [--xdg] [--csd] "
                   "[--title TEXT] [--log-input] [--size WxH] [--color RRGGBB] [--alpha AA] "
                   "[--argb] [--hold] [--crash]\n");
            return 1;
        }
    }

    int rc = 1;
    struct wl_display *dpy = NULL;
    struct wl_registry *reg = NULL;
    struct wl_surface *surf = NULL;
    struct wl_region *rgn = NULL;
    struct wl_shm_pool *pool = NULL;
    struct wl_buffer *buf = NULL;
    int shm_fd = -1;
    void *shm_map = MAP_FAILED;
    size_t shm_size = 0;

    struct client_state st;
    memset(&st, 0, sizeof(st));
    st.popup_shm_fd = -1;
    st.popup_shm_map = MAP_FAILED;
    st.log_input = log_input;
    st.label = label;

    dpy = wl_display_connect(socket_name);
    if (!dpy) {
        printf("[ERR] wl_client: wl_display_connect failed\n");
        return 1;
    }

    reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &registry_listener, &st);
    if (wl_display_roundtrip(dpy) < 0) {
        printf("[ERR] wl_client: initial roundtrip failed\n");
        goto cleanup;
    }

    if (!st.compositor || !st.output || !st.shm) {
        printf("[ERR] wl_client: missing wl_compositor, wl_output, or wl_shm global\n");
        goto cleanup;
    }

    if (st.xdg_out_mgr && st.output) {
        st.xdg_out = zxdg_output_manager_v1_get_xdg_output(st.xdg_out_mgr, st.output);
        zxdg_output_v1_add_listener(st.xdg_out, &xdg_out_listener, &st);
    }

    if (wl_display_roundtrip(dpy) < 0) {
        printf("[ERR] wl_client: globals roundtrip failed\n");
        goto cleanup;
    }
    if (st.seat && wl_display_roundtrip(dpy) < 0) {
        printf("[ERR] wl_client: seat roundtrip failed\n");
        goto cleanup;
    }

    if (!st.has_argb8888 || !st.has_xrgb8888) {
        printf("[ERR] wl_client: missing expected wl_shm formats (argb=%d xrgb=%d)\n",
               st.has_argb8888, st.has_xrgb8888);
        goto cleanup;
    }

    surf = wl_compositor_create_surface(st.compositor);
    rgn = wl_compositor_create_region(st.compositor);
    if (!surf || !rgn) {
        printf("[ERR] wl_client: failed to create surface/region\n");
        goto cleanup;
    }
    if (st.frac_mgr) {
        st.frac_scale = wp_fractional_scale_manager_v1_get_fractional_scale(st.frac_mgr, surf);
        wp_fractional_scale_v1_add_listener(st.frac_scale, &frac_scale_listener, &st);
    }

    if (use_xdg) {
        if (!st.wm_base) {
            printf("[ERR] wl_client: xdg_wm_base global unavailable\n");
            goto cleanup;
        }
        st.xdg_surf = xdg_wm_base_get_xdg_surface(st.wm_base, surf);
        xdg_surface_add_listener(st.xdg_surf, &xdg_surface_listener, &st);
        st.xdg_toplevel = xdg_surface_get_toplevel(st.xdg_surf);
        xdg_toplevel_add_listener(st.xdg_toplevel, &xdg_toplevel_listener, &st);
        xdg_toplevel_set_title(st.xdg_toplevel, title ? title : "WinLinux Window");
        if (st.deco_mgr) {
            st.xdg_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(st.deco_mgr,
                                                                             st.xdg_toplevel);
            zxdg_toplevel_decoration_v1_add_listener(st.xdg_deco, &xdg_deco_listener, &st);
            if (use_csd) {
                zxdg_toplevel_decoration_v1_set_mode(
                    st.xdg_deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
            }
        }
        wl_surface_commit(surf);
        while (!st.xdg_configured) {
            if (wl_display_dispatch(dpy) < 0) {
                printf("[ERR] wl_client: failed waiting for xdg_surface.configure\n");
                goto cleanup;
            }
        }
    }

    int32_t stride = buf_w * 4;
    shm_size = (size_t)stride * (size_t)buf_h;
    shm_fd = memfd_create("winlinux-wl-client", MFD_CLOEXEC);
    if (shm_fd < 0 || ftruncate(shm_fd, (off_t)shm_size) < 0) {
        printf("[ERR] wl_client: memfd_create/ftruncate failed: %s\n", strerror(errno));
        goto cleanup;
    }
    shm_map = mmap(NULL, shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (shm_map == MAP_FAILED) {
        printf("[ERR] wl_client: mmap failed: %s\n", strerror(errno));
        goto cleanup;
    }

    int use_argb = (force_argb || alpha < 0xffu);
    uint32_t r = (rgb >> 16) & 0xffu;
    uint32_t g = (rgb >> 8) & 0xffu;
    uint32_t b = rgb & 0xffu;
    uint32_t pixel = 0;
    if (use_argb) {
        uint32_t pr = div255_round(r * alpha);
        uint32_t pg = div255_round(g * alpha);
        uint32_t pb = div255_round(b * alpha);
        pixel = (alpha << 24) | (pr << 16) | (pg << 8) | pb;
    } else {
        /* Set a non-0xFF top byte in XRGB8888 to prove the compositor ignores the X channel. */
        pixel = (0x5au << 24) | (r << 16) | (g << 8) | b;
    }

    uint32_t *px = (uint32_t *)shm_map;
    size_t count = (size_t)buf_w * (size_t)buf_h;
    for (size_t i = 0; i < count; i++) {
        px[i] = pixel;
    }

    pool = wl_shm_create_pool(st.shm, shm_fd, (int32_t)shm_size);
    if (!pool) {
        printf("[ERR] wl_client: wl_shm_create_pool failed\n");
        goto cleanup;
    }
    buf = wl_shm_pool_create_buffer(pool, 0, buf_w, buf_h, stride,
                                    use_argb ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);
    if (!buf) {
        printf("[ERR] wl_client: wl_shm_pool_create_buffer failed\n");
        goto cleanup;
    }
    wl_buffer_add_listener(buf, &buffer_listener, &st);

    wl_region_add(rgn, 0, 0, buf_w, buf_h);
    if (!use_argb) {
        wl_surface_set_opaque_region(surf, rgn);
    }
    wl_surface_attach(surf, buf, 0, 0);
    wl_surface_damage_buffer(surf, 0, 0, buf_w, buf_h);

    if (crash_mode) {
        wl_surface_commit(surf);
        wl_display_flush(dpy);
        printf("[OK] wl_client: abrupt disconnect simulated\n");
        fflush(stdout);
        _exit(0);
    }

    struct wl_callback *cb = wl_surface_frame(surf);
    if (!cb) {
        printf("[ERR] wl_client: wl_surface_frame failed\n");
        goto cleanup;
    }
    wl_callback_add_listener(cb, &frame_listener, &st);
    wl_surface_commit(surf);

    while (st.frame_cb_fired < 1 || st.buffer_released < 1) {
        if (wl_display_dispatch(dpy) < 0) {
            printf("[ERR] wl_client: dispatch failed while waiting for frame/release\n");
            goto cleanup;
        }
    }

    if (use_popup && st.xdg_surf && st.wm_base) {
        struct xdg_positioner *pos = xdg_wm_base_create_positioner(st.wm_base);
        xdg_positioner_set_size(pos, 100, 60);
        xdg_positioner_set_anchor_rect(pos, 10, 10, 20, 20);
        xdg_positioner_set_anchor(pos, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
        xdg_positioner_set_gravity(pos, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
        xdg_positioner_set_constraint_adjustment(
            pos, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_X |
                     XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y |
                     XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X |
                     XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);

        st.popup_surf = wl_compositor_create_surface(st.compositor);
        st.popup_xdg = xdg_wm_base_get_xdg_surface(st.wm_base, st.popup_surf);
        xdg_surface_add_listener(st.popup_xdg, &popup_xdg_listener, &st);
        st.xdg_popup = xdg_surface_get_popup(st.popup_xdg, st.xdg_surf, pos);
        xdg_popup_add_listener(st.xdg_popup, &xdg_popup_listener, &st);
        xdg_positioner_destroy(pos);
        wl_surface_commit(st.popup_surf);
        while (!st.popup_configured) {
            if (wl_display_dispatch(dpy) < 0) {
                goto cleanup;
            }
        }
        int32_t pw = st.popup_w > 0 ? st.popup_w : 100;
        int32_t ph = st.popup_h > 0 ? st.popup_h : 60;
        st.popup_shm_size = (size_t)pw * (size_t)ph * 4u;
        st.popup_shm_fd = memfd_create("winlinux-wl-popup", MFD_CLOEXEC);
        if (st.popup_shm_fd < 0 || ftruncate(st.popup_shm_fd, (off_t)st.popup_shm_size) < 0) {
            goto cleanup;
        }
        st.popup_shm_map =
            mmap(NULL, st.popup_shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, st.popup_shm_fd, 0);
        if (st.popup_shm_map == MAP_FAILED) {
            goto cleanup;
        }
        uint32_t *ppx = (uint32_t *)st.popup_shm_map;
        for (size_t i = 0; i < (size_t)pw * (size_t)ph; i++) {
            ppx[i] = 0xffe8c820u;
        }
        st.popup_pool = wl_shm_create_pool(st.shm, st.popup_shm_fd, (int32_t)st.popup_shm_size);
        st.popup_buf =
            wl_shm_pool_create_buffer(st.popup_pool, 0, pw, ph, pw * 4, WL_SHM_FORMAT_XRGB8888);
        wl_surface_attach(st.popup_surf, st.popup_buf, 0, 0);
        wl_surface_damage_buffer(st.popup_surf, 0, 0, pw, ph);
        struct wl_callback *pcb = wl_surface_frame(st.popup_surf);
        int prev_cb = st.frame_cb_fired;
        if (pcb) {
            wl_callback_add_listener(pcb, &frame_listener, &st);
        }
        wl_surface_commit(st.popup_surf);
        while (pcb && st.frame_cb_fired <= prev_cb) {
            if (wl_display_dispatch(dpy) < 0) {
                goto cleanup;
            }
        }
        printf("[XDG:%s] popup cfg=%d,%d,%dx%d\n", st.label, st.popup_x, st.popup_y, pw, ph);
        fflush(stdout);
    }

    printf("[OK] wl_client: connected pid=%d make=%s output=%s outputs=%d xdg_out=%dx%d+%d+%d "
           "mode=%dx%d@%d scale=%d pref_scale=%u done=%d shm=argb,xrgb seat=%s keymap=%u "
           "repeat=%d,%d buf=%dx%d fmt=%s released=%d frame_cb=%d\n",
           (int)getpid(), st.make, st.name, st.output_count, st.xdg_out_w, st.xdg_out_h,
           st.xdg_out_x, st.xdg_out_y, st.width, st.height, st.refresh_mhz, st.scale,
           st.pref_scale_120, st.done_count, st.seat_name[0] ? st.seat_name : "none",
           st.keymap_size, st.repeat_rate, st.repeat_delay, buf_w, buf_h,
           use_argb ? "argb" : "xrgb", st.buffer_released, st.frame_cb_fired);
    fflush(stdout);

    if (hold_mode) {
        signal(SIGINT, on_stop_signal);
        signal(SIGTERM, on_stop_signal);
        int dfd = wl_display_get_fd(dpy);
        while (!stop_requested) {
            if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
                break;
            }
            struct pollfd pfd;
            pfd.fd = dfd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            int pr = poll(&pfd, 1, 200);
            if (pr < 0) {
                if (errno == EINTR) {
                    continue;
                }
                break;
            }
            if (pr > 0 && wl_display_dispatch(dpy) < 0) {
                printf("[OK] wl_client: compositor connection lost\n");
                fflush(stdout);
                break;
            }
        }
    }

    rc = 0;

cleanup:
    if (buf) {
        wl_buffer_destroy(buf);
    }
    if (pool) {
        wl_shm_pool_destroy(pool);
    }
    if (shm_map != MAP_FAILED) {
        munmap(shm_map, shm_size);
    }
    if (shm_fd >= 0) {
        close(shm_fd);
    }
    if (rgn) {
        wl_region_destroy(rgn);
    }
    if (surf) {
        wl_surface_destroy(surf);
    }
    if (st.popup_buf) {
        wl_buffer_destroy(st.popup_buf);
    }
    if (st.popup_pool) {
        wl_shm_pool_destroy(st.popup_pool);
    }
    if (st.popup_shm_map != MAP_FAILED) {
        munmap(st.popup_shm_map, st.popup_shm_size);
    }
    if (st.popup_shm_fd >= 0) {
        close(st.popup_shm_fd);
    }
    if (st.xdg_popup) {
        xdg_popup_destroy(st.xdg_popup);
    }
    if (st.popup_xdg) {
        xdg_surface_destroy(st.popup_xdg);
    }
    if (st.popup_surf) {
        wl_surface_destroy(st.popup_surf);
    }
    if (st.xdg_deco) {
        zxdg_toplevel_decoration_v1_destroy(st.xdg_deco);
    }
    if (st.xdg_toplevel) {
        xdg_toplevel_destroy(st.xdg_toplevel);
    }
    if (st.xdg_surf) {
        xdg_surface_destroy(st.xdg_surf);
    }
    if (st.deco_mgr) {
        zxdg_decoration_manager_v1_destroy(st.deco_mgr);
    }
    if (st.wm_base) {
        xdg_wm_base_destroy(st.wm_base);
    }
    if (st.keyboard) {
        wl_keyboard_release(st.keyboard);
    }
    if (st.pointer) {
        wl_pointer_release(st.pointer);
    }
    if (st.seat) {
        wl_seat_release(st.seat);
    }
    if (st.shm) {
        wl_shm_destroy(st.shm);
    }
    if (st.frac_scale) {
        wp_fractional_scale_v1_destroy(st.frac_scale);
    }
    if (st.frac_mgr) {
        wp_fractional_scale_manager_v1_destroy(st.frac_mgr);
    }
    if (st.viewporter) {
        wp_viewporter_destroy(st.viewporter);
    }
    if (st.xdg_out) {
        zxdg_output_v1_destroy(st.xdg_out);
    }
    if (st.xdg_out_mgr) {
        zxdg_output_manager_v1_destroy(st.xdg_out_mgr);
    }
    if (st.output) {
        wl_output_release(st.output);
    }
    if (st.compositor) {
        wl_compositor_destroy(st.compositor);
    }
    if (reg) {
        wl_registry_destroy(reg);
    }
    if (dpy) {
        wl_display_roundtrip(dpy);
        wl_display_disconnect(dpy);
    }
    return rc;
}
