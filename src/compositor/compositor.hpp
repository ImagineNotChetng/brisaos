#ifndef WINLINUX_COMPOSITOR_COMPOSITOR_HPP
#define WINLINUX_COMPOSITOR_COMPOSITOR_HPP

#include "cursor.hpp"
#include "input.h"
#include "output.hpp"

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
    size_t active_regions;
    uint64_t flip_count;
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

    struct SurfaceRecord {
        Compositor *comp;
    };

    struct RegionRecord {
        Compositor *comp;
    };

    bool render_frame();
    void sync_input_sources();
    void clear_input_sources();
    void drain_input_queue();
    void send_output_info(struct wl_resource *resource, bool initial);

    static int on_drm_readable(int fd, uint32_t mask, void *data);
    static int on_drm_hotplug(int fd, uint32_t mask, void *data);
    static int on_input_readable(int fd, uint32_t mask, void *data);
    static int on_signal(int sig, void *data);
    static int on_timer(void *data);

    static void on_client_created(struct wl_listener *listener, void *data);
    static void on_client_destroyed(struct wl_listener *listener, void *data);

    static void bind_compositor(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void bind_output(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void on_output_resource_destroy(struct wl_resource *resource);
    static void on_surface_resource_destroy(struct wl_resource *resource);
    static void on_region_resource_destroy(struct wl_resource *resource);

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

    bool initialized_;
    bool running_;
    bool dirty_;
    bool flip_pending_;
    bool verbose_;
    int exit_rc_;

    size_t active_clients_;
    uint64_t total_clients_;
    size_t active_surfaces_;
    size_t active_regions_;
};

} // namespace comp

#endif
