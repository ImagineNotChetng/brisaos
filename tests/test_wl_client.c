#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>

struct client_state {
    struct wl_compositor *compositor;
    struct wl_output *output;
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

static void on_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms) {
    (void)time_ms;
    struct client_state *st = (struct client_state *)data;
    st->frame_cb_fired++;
    wl_callback_destroy(cb);
}

static const struct wl_callback_listener frame_listener = {
    .done = on_frame_done,
};

static void on_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                      uint32_t version) {
    struct client_state *st = (struct client_state *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        uint32_t v = version < 4u ? version : 4u;
        st->compositor = (struct wl_compositor *)wl_registry_bind(reg, name,
                                                                  &wl_compositor_interface, v);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        uint32_t v = version < 4u ? version : 4u;
        st->output = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, v);
        wl_output_add_listener(st->output, &output_listener, st);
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

int main(int argc, char **argv) {
    const char *socket_name = NULL;
    int crash_mode = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            socket_name = argv[++i];
        } else if (strcmp(argv[i], "--crash") == 0) {
            crash_mode = 1;
        } else {
            printf("Usage: test_wl_client [-s SOCKET] [--crash]\n");
            return 1;
        }
    }

    struct wl_display *dpy = wl_display_connect(socket_name);
    if (!dpy) {
        printf("[ERR] wl_client: wl_display_connect failed\n");
        return 1;
    }

    struct client_state st;
    memset(&st, 0, sizeof(st));

    struct wl_registry *reg = wl_display_get_registry(dpy);
    wl_registry_add_listener(reg, &registry_listener, &st);
    if (wl_display_roundtrip(dpy) < 0) {
        printf("[ERR] wl_client: initial roundtrip failed\n");
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 1;
    }

    if (!st.compositor || !st.output) {
        printf("[ERR] wl_client: missing wl_compositor or wl_output global\n");
        if (st.output) {
            wl_output_release(st.output);
        }
        if (st.compositor) {
            wl_compositor_destroy(st.compositor);
        }
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 1;
    }

    if (wl_display_roundtrip(dpy) < 0) {
        printf("[ERR] wl_client: output roundtrip failed\n");
        wl_output_release(st.output);
        wl_compositor_destroy(st.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 1;
    }

    struct wl_surface *surf = wl_compositor_create_surface(st.compositor);
    struct wl_region *rgn = wl_compositor_create_region(st.compositor);
    if (!surf || !rgn) {
        printf("[ERR] wl_client: failed to create surface/region\n");
        if (rgn) {
            wl_region_destroy(rgn);
        }
        if (surf) {
            wl_surface_destroy(surf);
        }
        wl_output_release(st.output);
        wl_compositor_destroy(st.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 1;
    }

    if (crash_mode) {
        wl_display_flush(dpy);
        printf("[OK] wl_client: abrupt disconnect simulated\n");
        fflush(stdout);
        _exit(0);
    }

    wl_region_add(rgn, 0, 0, 64, 64);
    wl_surface_set_opaque_region(surf, rgn);
    struct wl_callback *cb = wl_surface_frame(surf);
    wl_callback_add_listener(cb, &frame_listener, &st);
    wl_surface_commit(surf);
    if (wl_display_roundtrip(dpy) < 0) {
        printf("[ERR] wl_client: commit roundtrip failed\n");
        wl_region_destroy(rgn);
        wl_surface_destroy(surf);
        wl_output_release(st.output);
        wl_compositor_destroy(st.compositor);
        wl_registry_destroy(reg);
        wl_display_disconnect(dpy);
        return 1;
    }

    printf("[OK] wl_client: connected make=%s output=%s mode=%dx%d@%d scale=%d done=%d frame_cb=%d\n",
           st.make, st.name, st.width, st.height, st.refresh_mhz, st.scale, st.done_count,
           st.frame_cb_fired);
    fflush(stdout);

    wl_region_destroy(rgn);
    wl_surface_destroy(surf);
    wl_output_release(st.output);
    wl_compositor_destroy(st.compositor);
    wl_registry_destroy(reg);
    wl_display_roundtrip(dpy);
    wl_display_disconnect(dpy);
    return 0;
}
