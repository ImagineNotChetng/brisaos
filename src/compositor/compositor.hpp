#ifndef WINLINUX_COMPOSITOR_COMPOSITOR_HPP
#define WINLINUX_COMPOSITOR_COMPOSITOR_HPP

#include "cursor.hpp"
#include "input.h"
#include "output.hpp"
#include "region.hpp"

#include <stddef.h>
#include <stdint.h>
#include <wayland-server-core.h>

namespace comp {

struct CompositorConfig {
    const char *socket_name;     /* NULL -> auto ("wayland-0") */
    const char *keymap_name;     /* NULL -> /etc/keymap (fallback "us") */
    gfx::CursorMode cursor_mode; /* Auto, Software, or Hardware */
    int32_t duration_sec;        /* 0 -> run until signal or stop() */
    bool open_evdev;             /* true in production, false in host unit tests */
    bool verbose;                /* log client lifecycle and completed frames */
    bool install_signals;        /* true in production, false in host unit tests */
};

struct CompositorStats {
    size_t active_clients;
    uint64_t total_clients;
    size_t active_surfaces;
    size_t mapped_surfaces;
    size_t active_regions;
    uint64_t committed_buffers;
    uint64_t flip_count;
    uint64_t total_frames_rendered;
    uint64_t total_damaged_pixels;
    uint64_t last_frame_damaged_pixels;
    uint64_t last_frame_backdrop_pixels;
    uint64_t last_frame_drawn_surfaces;
};

/* Ensures $XDG_RUNTIME_DIR exists (defaulting to /run/user/0 with mode 0700). */
bool ensure_runtime_dir(char *out_dir, size_t out_sz);

/* Core Wayland compositor owning the display socket, event loop, output backend, and input. */
class Compositor {
  public:
    Compositor();
    ~Compositor();

    Compositor(const Compositor &) = delete;
    Compositor &operator=(const Compositor &) = delete;

    bool init(Output output, const CompositorConfig &cfg);
    void destroy();

    /* Runs the epoll-backed Wayland event loop until stopped (0% CPU when idle). */
    int run();

    /* Performs one non-blocking or bounded event-loop dispatch step (returns < 0 on error). */
    int step(int timeout_ms);

    void stop();

    /* Feeds a normalized input event directly (used by evdev dispatch and host unit tests). */
    void feed_input_event(const struct gfx_input_event &ev);

    /* Updates bounds and broadcasts wl_output mode changes after a resize/hotplug. */
    void notify_output_changed();

    /* Stacking order and placement helpers (bottom-to-top z-index: 0 = bottom). */
    size_t mapped_surface_count() const { return mapped_surfaces_; }
    uint32_t mapped_surface_id_at(size_t z_index) const;
    bool raise_surface_by_id(uint32_t surface_id);
    bool lower_surface_by_id(uint32_t surface_id);
    bool move_surface_by_id(uint32_t surface_id, int32_t x, int32_t y);

    const char *socket_name() const { return socket_name_; }
    const char *runtime_dir() const { return runtime_dir_; }
    const gfx::Cursor &cursor() const { return cursor_; }
    CompositorStats stats() const;
    size_t input_device_count() const { return input_.dev_count; }
    bool running() const { return running_; }

  private:
    struct TrackedFd {
        int fd;
        struct wl_event_source *source;
    };

    struct OutputClientNode {
        struct wl_resource *resource;
        struct wl_list link;
    };

    struct ClientCreatedHook {
        Compositor *comp;
        struct wl_listener listener;
    };

    struct ClientRecord {
        Compositor *comp;
        pid_t pid;
        uid_t uid;
        gid_t gid;
        struct wl_listener destroy_listener;
    };

    struct DamageBox {
        bool active;
        int64_t x0;
        int64_t y0;
        int64_t x1;
        int64_t y1;

        void reset() {
            active = false;
            x0 = 0;
            y0 = 0;
            x1 = 0;
            y1 = 0;
        }

        void add(int32_t x, int32_t y, int32_t w, int32_t h) {
            if (w <= 0 || h <= 0) {
                return;
            }
            int64_t nx0 = static_cast<int64_t>(x);
            int64_t ny0 = static_cast<int64_t>(y);
            int64_t nx1 = nx0 + static_cast<int64_t>(w);
            int64_t ny1 = ny0 + static_cast<int64_t>(h);
            if (!active) {
                active = true;
                x0 = nx0;
                y0 = ny0;
                x1 = nx1;
                y1 = ny1;
                return;
            }
            if (nx0 < x0) {
                x0 = nx0;
            }
            if (ny0 < y0) {
                y0 = ny0;
            }
            if (nx1 > x1) {
                x1 = nx1;
            }
            if (ny1 > y1) {
                y1 = ny1;
            }
        }
    };

    struct FrameCallbackNode {
        struct wl_resource *resource;
        struct wl_list link;
    };

    struct SurfaceRecord {
        Compositor *comp;
        struct wl_resource *resource;
        struct wl_list link;
        uint32_t id;

        bool pending_buffer_attached;
        struct wl_resource *pending_buffer;
        struct wl_listener pending_buffer_destroy;
        int32_t pending_dx;
        int32_t pending_dy;
        DamageBox pending_surface_damage;
        DamageBox pending_buffer_damage;
        int32_t pending_scale;
        int32_t pending_transform;
        Region pending_opaque_region;
        bool pending_has_input_region;
        Region pending_input_region;
        struct wl_list pending_frame_callbacks;

        SurfaceTexture texture;
        int32_t width;
        int32_t height;
        BufferFormat format;
        int32_t scale;
        int32_t transform;
        int32_t x;
        int32_t y;
        bool placed;
        bool mapped;
        Region opaque_region;
        bool has_input_region;
        Region input_region;
        Region render_clip;
        struct wl_list committed_frame_callbacks;
    };

    struct RegionRecord {
        Compositor *comp;
        Region region;
    };

    gfx::Rect output_rect() const;
    gfx::Rect surface_rect(const SurfaceRecord *surf) const;
    gfx::Rect cursor_screen_rect() const;
    void add_damage_rect(const gfx::Rect &r);
    void damage_all();

    SurfaceRecord *find_surface_by_id(uint32_t id) const;
    void raise_surface(SurfaceRecord *surf);
    void lower_surface(SurfaceRecord *surf);
    void move_surface(SurfaceRecord *surf, int32_t x, int32_t y);

    bool render_frame();
    void finish_frame();
    void sync_input_sources();
    void clear_input_sources();
    void drain_input_queue();
    void send_output_info(struct wl_resource *resource, bool initial);
    void place_surface_default(SurfaceRecord *surf);
    void detach_pending_buffer(SurfaceRecord *surf);
    void unmap_surface(SurfaceRecord *surf);
    bool import_surface_buffer(SurfaceRecord *surf, struct wl_resource *buf_res, int32_t dx,
                               int32_t dy, bool opaque_changed);

    static int on_drm_readable(int fd, uint32_t mask, void *data);
    static int on_drm_hotplug(int fd, uint32_t mask, void *data);
    static int on_input_readable(int fd, uint32_t mask, void *data);
    static int on_signal(int sig, void *data);
    static int on_timer(void *data);

    static void on_client_created(struct wl_listener *listener, void *data);
    static void on_client_destroyed(struct wl_listener *listener, void *data);
    static void on_pending_buffer_destroy(struct wl_listener *listener, void *data);

    static void bind_compositor(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void bind_output(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void on_output_resource_destroy(struct wl_resource *resource);
    static void on_surface_resource_destroy(struct wl_resource *resource);
    static void on_region_resource_destroy(struct wl_resource *resource);
    static void on_frame_callback_destroy(struct wl_resource *resource);

    static void region_destroy(struct wl_client *client, struct wl_resource *resource);
    static void region_add(struct wl_client *client, struct wl_resource *resource, int32_t x,
                           int32_t y, int32_t width, int32_t height);
    static void region_subtract(struct wl_client *client, struct wl_resource *resource, int32_t x,
                                int32_t y, int32_t width, int32_t height);

    static void surface_destroy(struct wl_client *client, struct wl_resource *resource);
    static void surface_attach(struct wl_client *client, struct wl_resource *resource,
                               struct wl_resource *buffer, int32_t x, int32_t y);
    static void surface_damage(struct wl_client *client, struct wl_resource *resource, int32_t x,
                               int32_t y, int32_t width, int32_t height);
    static void surface_frame(struct wl_client *client, struct wl_resource *resource,
                              uint32_t callback);
    static void surface_set_opaque_region(struct wl_client *client, struct wl_resource *resource,
                                          struct wl_resource *region);
    static void surface_set_input_region(struct wl_client *client, struct wl_resource *resource,
                                         struct wl_resource *region);
    static void surface_commit(struct wl_client *client, struct wl_resource *resource);
    static void surface_set_buffer_transform(struct wl_client *client, struct wl_resource *resource,
                                             int32_t transform);
    static void surface_set_buffer_scale(struct wl_client *client, struct wl_resource *resource,
                                         int32_t scale);
    static void surface_damage_buffer(struct wl_client *client, struct wl_resource *resource,
                                      int32_t x, int32_t y, int32_t width, int32_t height);

    static void compositor_create_surface(struct wl_client *client, struct wl_resource *resource,
                                          uint32_t id);
    static void compositor_create_region(struct wl_client *client, struct wl_resource *resource,
                                         uint32_t id);

    Output output_;
    gfx::Cursor cursor_;
    struct gfx_input input_;
    bool input_initialized_;

    struct wl_display *display_;
    struct wl_event_loop *loop_;
    struct wl_global *compositor_global_;
    struct wl_global *output_global_;
    ClientCreatedHook client_created_hook_;
    bool client_listener_added_;
    struct wl_list output_clients_;
    struct wl_list surfaces_;
    struct wl_list inflight_frame_callbacks_;

    struct wl_event_source *drm_source_;
    struct wl_event_source *drm_hotplug_source_;
    struct wl_event_source *input_hotplug_source_;
    TrackedFd input_sources_[GFX_INPUT_MAX_DEVS];
    size_t input_source_count_;
    struct wl_event_source *sigint_source_;
    struct wl_event_source *sigterm_source_;
    struct wl_event_source *timer_source_;

    char runtime_dir_[256];
    char socket_name_[64];

    Region pending_damage_;
    Region prev_damage_;
    uint8_t full_repaint_remaining_;
    gfx::Rect last_sw_cursor_rect_;
    bool cursor_dirty_;

    bool initialized_;
    bool running_;
    bool dirty_;
    bool flip_pending_;
    bool verbose_;
    int exit_rc_;

    size_t active_clients_;
    uint64_t total_clients_;
    size_t active_surfaces_;
    size_t mapped_surfaces_;
    size_t active_regions_;
    uint64_t committed_buffers_;
    uint64_t total_frames_rendered_;
    uint64_t total_damaged_pixels_;
    uint64_t last_frame_damaged_pixels_;
    uint64_t last_frame_backdrop_pixels_;
    uint64_t last_frame_drawn_surfaces_;
    uint32_t next_surface_id_;
    int32_t next_surface_slot_;
};

} // namespace comp

#endif
