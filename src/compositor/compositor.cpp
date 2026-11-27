#include "compositor.hpp"

#include <errno.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wayland-server-protocol.h>

namespace comp {

namespace {

constexpr gfx::Color BACKDROP_COLOR = gfx::Color::rgb(18, 28, 46); /* #121c2e */

void surface_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void surface_attach(struct wl_client *client, struct wl_resource *resource,
                    struct wl_resource *buffer, int32_t x, int32_t y) {
    (void)client;
    (void)resource;
    (void)buffer;
    (void)x;
    (void)y;
}

void surface_damage(struct wl_client *client, struct wl_resource *resource, int32_t x, int32_t y,
                    int32_t width, int32_t height) {
    (void)client;
    (void)resource;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

void surface_frame(struct wl_client *client, struct wl_resource *resource, uint32_t callback) {
    (void)resource;
    struct wl_resource *cb = wl_resource_create(client, &wl_callback_interface, 1, callback);
    if (!cb) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_callback_send_done(cb, 0);
    wl_resource_destroy(cb);
}

void surface_set_opaque_region(struct wl_client *client, struct wl_resource *resource,
                               struct wl_resource *region) {
    (void)client;
    (void)resource;
    (void)region;
}

void surface_set_input_region(struct wl_client *client, struct wl_resource *resource,
                              struct wl_resource *region) {
    (void)client;
    (void)resource;
    (void)region;
}

void surface_commit(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    (void)resource;
}

void surface_set_buffer_transform(struct wl_client *client, struct wl_resource *resource,
                                  int32_t transform) {
    (void)client;
    (void)resource;
    (void)transform;
}

void surface_set_buffer_scale(struct wl_client *client, struct wl_resource *resource,
                              int32_t scale) {
    (void)client;
    (void)resource;
    (void)scale;
}

void surface_damage_buffer(struct wl_client *client, struct wl_resource *resource, int32_t x,
                           int32_t y, int32_t width, int32_t height) {
    (void)client;
    (void)resource;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

void region_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void region_add(struct wl_client *client, struct wl_resource *resource, int32_t x, int32_t y,
                int32_t width, int32_t height) {
    (void)client;
    (void)resource;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

void region_subtract(struct wl_client *client, struct wl_resource *resource, int32_t x, int32_t y,
                     int32_t width, int32_t height) {
    (void)client;
    (void)resource;
    (void)x;
    (void)y;
    (void)width;
    (void)height;
}

void output_release(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

const struct wl_surface_interface *get_surface_impl() {
    static struct wl_surface_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = surface_destroy;
        impl.attach = surface_attach;
        impl.damage = surface_damage;
        impl.frame = surface_frame;
        impl.set_opaque_region = surface_set_opaque_region;
        impl.set_input_region = surface_set_input_region;
        impl.commit = surface_commit;
        impl.set_buffer_transform = surface_set_buffer_transform;
        impl.set_buffer_scale = surface_set_buffer_scale;
        impl.damage_buffer = surface_damage_buffer;
        ready = true;
    }
    return &impl;
}

const struct wl_region_interface *get_region_impl() {
    static struct wl_region_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = region_destroy;
        impl.add = region_add;
        impl.subtract = region_subtract;
        ready = true;
    }
    return &impl;
}

const struct wl_output_interface *get_output_impl() {
    static struct wl_output_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.release = output_release;
        ready = true;
    }
    return &impl;
}

bool mkdir_if_missing(const char *path, mode_t mode) {
    if (mkdir(path, mode) == 0) {
        return true;
    }
    if (errno == EEXIST) {
        struct stat st;
        return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
    }
    return false;
}

} // namespace

bool ensure_runtime_dir(char *out_dir, size_t out_sz) {
    const char *env = getenv("XDG_RUNTIME_DIR");
    if (!env || env[0] == '\0') {
        if (!mkdir_if_missing("/run", 0755) || !mkdir_if_missing("/run/user", 0755) ||
            !mkdir_if_missing("/run/user/0", 0700)) {
            return false;
        }
        chmod("/run/user/0", 0700);
        if (setenv("XDG_RUNTIME_DIR", "/run/user/0", 1) < 0) {
            return false;
        }
        env = "/run/user/0";
    } else if (!mkdir_if_missing(env, 0700)) {
        return false;
    }

    if (out_dir && out_sz > 0) {
        int n = snprintf(out_dir, out_sz, "%s", env);
        if (n <= 0 || static_cast<size_t>(n) >= out_sz) {
            return false;
        }
    }
    return true;
}

Compositor::Compositor()
    : cursor_(1280, 800),
      input_initialized_(false),
      display_(nullptr),
      loop_(nullptr),
      compositor_global_(nullptr),
      output_global_(nullptr),
      client_listener_added_(false),
      drm_source_(nullptr),
      drm_hotplug_source_(nullptr),
      input_hotplug_source_(nullptr),
      input_source_count_(0),
      sigint_source_(nullptr),
      sigterm_source_(nullptr),
      timer_source_(nullptr),
      initialized_(false),
      running_(false),
      dirty_(false),
      flip_pending_(false),
      verbose_(false),
      exit_rc_(0),
      active_clients_(0),
      total_clients_(0),
      active_surfaces_(0),
      active_regions_(0) {
    memset(&input_, 0, sizeof(input_));
    input_.hotplug_fd = -1;
    memset(&client_created_hook_, 0, sizeof(client_created_hook_));
    wl_list_init(&output_clients_);
    memset(input_sources_, 0, sizeof(input_sources_));
    memset(runtime_dir_, 0, sizeof(runtime_dir_));
    memset(socket_name_, 0, sizeof(socket_name_));
}

Compositor::~Compositor() {
    destroy();
}

bool Compositor::init(Output output, const CompositorConfig &cfg) {
    destroy();

    if (!output.valid()) {
        printf("[ERR] compositor: invalid output backend\n");
        return false;
    }
    if (!ensure_runtime_dir(runtime_dir_, sizeof(runtime_dir_))) {
        printf("[ERR] compositor: failed to prepare XDG_RUNTIME_DIR: %s\n", strerror(errno));
        return false;
    }

    /* Abruptly disconnected Wayland clients must never kill the compositor with SIGPIPE. */
    signal(SIGPIPE, SIG_IGN);

    output_ = output;
    verbose_ = cfg.verbose;

    OutputInfo info = output_.info();
    if (info.width <= 0 || info.height <= 0) {
        printf("[ERR] compositor: invalid output dimensions %dx%d\n", info.width, info.height);
        return false;
    }

    cursor_.set_bounds(info.width, info.height);
    cursor_.move_to(info.width / 2, info.height / 2);
    if (!output_.attach_cursor(&cursor_, cfg.cursor_mode)) {
        printf("[ERR] compositor: hardware cursor plane unavailable\n");
        return false;
    }

    if (cfg.open_evdev) {
        if (gfx_input_init(&input_, cfg.keymap_name, info.width, info.height) < 0) {
            printf("[ERR] compositor: failed to initialize evdev input: %s\n", strerror(errno));
            output_.detach_cursor(&cursor_);
            return false;
        }
    } else {
        gfx_input_init_empty(&input_, info.width, info.height);
    }
    input_initialized_ = true;

    display_ = wl_display_create();
    if (!display_) {
        printf("[ERR] compositor: wl_display_create() failed\n");
        destroy();
        return false;
    }
    loop_ = wl_display_get_event_loop(display_);
    if (!loop_) {
        printf("[ERR] compositor: wl_display_get_event_loop() failed\n");
        destroy();
        return false;
    }

    wl_list_init(&output_clients_);
    client_created_hook_.comp = this;
    client_created_hook_.listener.notify = &Compositor::on_client_created;
    wl_display_add_client_created_listener(display_, &client_created_hook_.listener);
    client_listener_added_ = true;

    compositor_global_ =
        wl_global_create(display_, &wl_compositor_interface, 4, this, &Compositor::bind_compositor);
    output_global_ =
        wl_global_create(display_, &wl_output_interface, 4, this, &Compositor::bind_output);
    if (!compositor_global_ || !output_global_) {
        printf("[ERR] compositor: failed to register core Wayland globals\n");
        destroy();
        return false;
    }

    if (cfg.socket_name && cfg.socket_name[0]) {
        if (wl_display_add_socket(display_, cfg.socket_name) < 0) {
            printf("[ERR] compositor: wl_display_add_socket(%s) failed: %s\n", cfg.socket_name,
                   strerror(errno));
            destroy();
            return false;
        }
        snprintf(socket_name_, sizeof(socket_name_), "%s", cfg.socket_name);
    } else {
        const char *auto_name = wl_display_add_socket_auto(display_);
        if (!auto_name) {
            printf("[ERR] compositor: wl_display_add_socket_auto() failed: %s\n", strerror(errno));
            destroy();
            return false;
        }
        snprintf(socket_name_, sizeof(socket_name_), "%s", auto_name);
    }

    int dfd = output_.drm_fd();
    if (dfd >= 0) {
        drm_source_ =
            wl_event_loop_add_fd(loop_, dfd, WL_EVENT_READABLE, &Compositor::on_drm_readable, this);
        if (!drm_source_) {
            printf("[ERR] compositor: failed to register DRM fd in event loop\n");
            destroy();
            return false;
        }
    }

    int hfd = output_.hotplug_fd();
    if (hfd >= 0) {
        drm_hotplug_source_ =
            wl_event_loop_add_fd(loop_, hfd, WL_EVENT_READABLE, &Compositor::on_drm_hotplug, this);
    }

    if (input_.hotplug_fd >= 0) {
        input_hotplug_source_ = wl_event_loop_add_fd(loop_, input_.hotplug_fd, WL_EVENT_READABLE,
                                                     &Compositor::on_input_readable, this);
    }
    sync_input_sources();

    if (cfg.install_signals) {
        sigint_source_ = wl_event_loop_add_signal(loop_, SIGINT, &Compositor::on_signal, this);
        sigterm_source_ = wl_event_loop_add_signal(loop_, SIGTERM, &Compositor::on_signal, this);
        if (!sigint_source_ || !sigterm_source_) {
            printf("[ERR] compositor: failed to register signal handlers\n");
            destroy();
            return false;
        }
    }

    if (cfg.duration_sec > 0) {
        timer_source_ = wl_event_loop_add_timer(loop_, &Compositor::on_timer, this);
        if (!timer_source_ ||
            wl_event_source_timer_update(timer_source_, cfg.duration_sec * 1000) < 0) {
            printf("[ERR] compositor: failed to arm duration timer\n");
            destroy();
            return false;
        }
    }

    initialized_ = true;
    running_ = true;
    dirty_ = true;
    flip_pending_ = false;
    exit_rc_ = 0;
    return true;
}

void Compositor::clear_input_sources() {
    for (size_t i = 0; i < input_source_count_; i++) {
        if (input_sources_[i].source) {
            wl_event_source_remove(input_sources_[i].source);
            input_sources_[i].source = nullptr;
        }
        input_sources_[i].fd = -1;
    }
    input_source_count_ = 0;
}

void Compositor::sync_input_sources() {
    if (!loop_ || !input_initialized_) {
        return;
    }

    /* Check if the set of open evdev descriptors already matches. */
    bool same = (input_source_count_ == input_.dev_count);
    for (size_t i = 0; same && i < input_source_count_; i++) {
        if (input_sources_[i].fd != input_.devs[i].fd) {
            same = false;
        }
    }
    if (same) {
        return;
    }

    clear_input_sources();
    for (size_t i = 0; i < input_.dev_count && i < GFX_INPUT_MAX_DEVS; i++) {
        int fd = input_.devs[i].fd;
        if (fd < 0) {
            continue;
        }
        struct wl_event_source *src =
            wl_event_loop_add_fd(loop_, fd, WL_EVENT_READABLE, &Compositor::on_input_readable, this);
        if (src) {
            input_sources_[input_source_count_].fd = fd;
            input_sources_[input_source_count_].source = src;
            input_source_count_++;
        }
    }
}

void Compositor::destroy() {
    running_ = false;

    clear_input_sources();
    if (input_hotplug_source_) {
        wl_event_source_remove(input_hotplug_source_);
        input_hotplug_source_ = nullptr;
    }
    if (drm_hotplug_source_) {
        wl_event_source_remove(drm_hotplug_source_);
        drm_hotplug_source_ = nullptr;
    }
    if (drm_source_) {
        wl_event_source_remove(drm_source_);
        drm_source_ = nullptr;
    }
    if (sigint_source_) {
        wl_event_source_remove(sigint_source_);
        sigint_source_ = nullptr;
    }
    if (sigterm_source_) {
        wl_event_source_remove(sigterm_source_);
        sigterm_source_ = nullptr;
    }
    if (timer_source_) {
        wl_event_source_remove(timer_source_);
        timer_source_ = nullptr;
    }

    if (display_) {
        if (client_listener_added_) {
            wl_list_remove(&client_created_hook_.listener.link);
            client_listener_added_ = false;
        }
        wl_display_destroy_clients(display_);
        if (output_global_) {
            wl_global_destroy(output_global_);
            output_global_ = nullptr;
        }
        if (compositor_global_) {
            wl_global_destroy(compositor_global_);
            compositor_global_ = nullptr;
        }
        wl_display_destroy(display_);
        display_ = nullptr;
        loop_ = nullptr;
    }

    if (output_.valid()) {
        output_.detach_cursor(&cursor_);
    }
    if (input_initialized_) {
        gfx_input_close(&input_);
        input_initialized_ = false;
    }

    initialized_ = false;
    dirty_ = false;
    flip_pending_ = false;
    active_clients_ = 0;
    active_surfaces_ = 0;
    active_regions_ = 0;
    socket_name_[0] = '\0';
}

bool Compositor::render_frame() {
    if (!initialized_ || flip_pending_) {
        return false;
    }
    if (!output_.begin_frame()) {
        return false;
    }

    OutputInfo info = output_.info();
    output_.clear(BACKDROP_COLOR);
    output_.draw_cursor(cursor_);

    gfx::Rect full_damage{0, 0, info.width, info.height};
    bool pending = false;
    if (!output_.present(&full_damage, 1, &pending)) {
        printf("[ERR] compositor: output present failed: %s\n", strerror(errno));
        return false;
    }
    dirty_ = false;
    flip_pending_ = pending;

    if (!flip_pending_ && verbose_) {
        OutputInfo after = output_.info();
        printf("[FRAME] flips=%llu pos=%d,%d clients=%zu\n",
               static_cast<unsigned long long>(after.flip_count), cursor_.x(), cursor_.y(),
               active_clients_);
        fflush(stdout);
    }
    return true;
}

int Compositor::step(int timeout_ms) {
    if (!initialized_) {
        return -1;
    }
    if (dirty_ && !flip_pending_) {
        render_frame();
    }
    wl_display_flush_clients(display_);

    int rc = wl_event_loop_dispatch(loop_, timeout_ms);
    if (rc < 0 && errno != EINTR) {
        printf("[ERR] compositor: wl_event_loop_dispatch failed: %s\n", strerror(errno));
        exit_rc_ = 1;
        running_ = false;
        return -1;
    }

    if (running_ && dirty_ && !flip_pending_) {
        render_frame();
    }
    wl_display_flush_clients(display_);
    return 0;
}

int Compositor::run() {
    if (!initialized_) {
        return 1;
    }
    running_ = true;
    while (running_) {
        if (step(-1) < 0) {
            break;
        }
    }
    return exit_rc_;
}

void Compositor::stop() {
    running_ = false;
}

void Compositor::feed_input_event(const struct gfx_input_event &ev) {
    switch (ev.type) {
    case GFX_INPUT_POINTER_MOTION: {
        int32_t ox = cursor_.x();
        int32_t oy = cursor_.y();
        cursor_.move_by(ev.dx, ev.dy);
        if ((cursor_.x() != ox || cursor_.y() != oy) && !cursor_.using_hardware()) {
            dirty_ = true;
        }
        break;
    }
    case GFX_INPUT_POINTER_ABS: {
        int32_t ox = cursor_.x();
        int32_t oy = cursor_.y();
        cursor_.move_to(ev.x, ev.y);
        if ((cursor_.x() != ox || cursor_.y() != oy) && !cursor_.using_hardware()) {
            dirty_ = true;
        }
        break;
    }
    case GFX_INPUT_KEY:
        if (ev.value == 1 && ev.code == KEY_BACKSPACE &&
            (ev.modifiers & (GFX_MOD_CTRL | GFX_MOD_ALT)) == (GFX_MOD_CTRL | GFX_MOD_ALT)) {
            stop();
        }
        break;
    default:
        break;
    }
}

void Compositor::drain_input_queue() {
    struct gfx_input_event ev;
    while (gfx_input_next(&input_, &ev)) {
        feed_input_event(ev);
    }
}

void Compositor::send_output_info(struct wl_resource *resource, bool initial) {
    OutputInfo info = output_.info();
    uint32_t version = static_cast<uint32_t>(wl_resource_get_version(resource));
    int32_t refresh_mhz = static_cast<int32_t>(info.refresh_hz * 1000u);

    if (initial) {
        wl_output_send_geometry(resource, 0, 0, static_cast<int32_t>(info.mm_width),
                                static_cast<int32_t>(info.mm_height), WL_OUTPUT_SUBPIXEL_UNKNOWN,
                                "WinLinux", info.name, WL_OUTPUT_TRANSFORM_NORMAL);
    }
    wl_output_send_mode(resource, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, info.width,
                        info.height, refresh_mhz);
    if (initial && version >= WL_OUTPUT_SCALE_SINCE_VERSION) {
        wl_output_send_scale(resource, 1);
    }
    if (initial && version >= WL_OUTPUT_NAME_SINCE_VERSION) {
        wl_output_send_name(resource, info.name);
    }
    if (initial && version >= WL_OUTPUT_DESCRIPTION_SINCE_VERSION) {
        wl_output_send_description(resource, "WinLinux Display Output");
    }
    if (version >= WL_OUTPUT_DONE_SINCE_VERSION) {
        wl_output_send_done(resource);
    }
}

void Compositor::notify_output_changed() {
    if (!initialized_) {
        return;
    }
    OutputInfo info = output_.info();
    gfx_input_set_screen_size(&input_, info.width, info.height);
    cursor_.set_bounds(info.width, info.height);
    flip_pending_ = false;
    dirty_ = true;

    OutputClientNode *node = nullptr;
    wl_list_for_each(node, &output_clients_, link) {
        send_output_info(node->resource, false);
    }
}

CompositorStats Compositor::stats() const {
    CompositorStats s{};
    s.active_clients = active_clients_;
    s.total_clients = total_clients_;
    s.active_surfaces = active_surfaces_;
    s.active_regions = active_regions_;
    s.flip_count = output_.valid() ? output_.info().flip_count : 0;
    return s;
}

int Compositor::on_drm_readable(int fd, uint32_t mask, void *data) {
    (void)fd;
    (void)mask;
    auto *self = static_cast<Compositor *>(data);
    if (self->output_.handle_page_flip()) {
        self->flip_pending_ = false;
        if (self->verbose_) {
            OutputInfo info = self->output_.info();
            printf("[FRAME] flips=%llu pos=%d,%d clients=%zu\n",
                   static_cast<unsigned long long>(info.flip_count), self->cursor_.x(),
                   self->cursor_.y(), self->active_clients_);
            fflush(stdout);
        }
    }
    return 0;
}

int Compositor::on_drm_hotplug(int fd, uint32_t mask, void *data) {
    (void)fd;
    (void)mask;
    auto *self = static_cast<Compositor *>(data);
    if (self->output_.handle_hotplug()) {
        self->notify_output_changed();
    }
    return 0;
}

int Compositor::on_input_readable(int fd, uint32_t mask, void *data) {
    (void)fd;
    (void)mask;
    auto *self = static_cast<Compositor *>(data);
    if (gfx_input_poll(&self->input_, 0) >= 0) {
        self->drain_input_queue();
        self->sync_input_sources();
    }
    return 0;
}

int Compositor::on_signal(int sig, void *data) {
    (void)sig;
    auto *self = static_cast<Compositor *>(data);
    self->stop();
    return 0;
}

int Compositor::on_timer(void *data) {
    auto *self = static_cast<Compositor *>(data);
    self->stop();
    return 0;
}

void Compositor::on_client_created(struct wl_listener *listener, void *data) {
    ClientCreatedHook *hook = wl_container_of(listener, hook, listener);
    Compositor *self = hook->comp;
    auto *client = static_cast<struct wl_client *>(data);

    auto *rec = static_cast<ClientRecord *>(calloc(1, sizeof(ClientRecord)));
    if (!rec) {
        wl_client_post_no_memory(client);
        return;
    }
    rec->comp = self;
    wl_client_get_credentials(client, &rec->pid, &rec->uid, &rec->gid);
    rec->destroy_listener.notify = &Compositor::on_client_destroyed;
    wl_client_add_destroy_listener(client, &rec->destroy_listener);

    self->active_clients_++;
    self->total_clients_++;
    if (self->verbose_) {
        printf("[COMP] client connected (pid=%d active=%zu total=%llu)\n",
               static_cast<int>(rec->pid), self->active_clients_,
               static_cast<unsigned long long>(self->total_clients_));
        fflush(stdout);
    }
}

void Compositor::on_client_destroyed(struct wl_listener *listener, void *data) {
    (void)data;
    ClientRecord *rec = wl_container_of(listener, rec, destroy_listener);
    Compositor *self = rec->comp;
    if (self->active_clients_ > 0) {
        self->active_clients_--;
    }
    if (self->verbose_) {
        printf("[COMP] client disconnected (pid=%d active=%zu)\n", static_cast<int>(rec->pid),
               self->active_clients_);
        fflush(stdout);
    }
    free(rec);
}

void Compositor::on_surface_resource_destroy(struct wl_resource *resource) {
    auto *rec = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (rec) {
        if (rec->comp && rec->comp->active_surfaces_ > 0) {
            rec->comp->active_surfaces_--;
        }
        free(rec);
    }
}

void Compositor::on_region_resource_destroy(struct wl_resource *resource) {
    auto *rec = static_cast<RegionRecord *>(wl_resource_get_user_data(resource));
    if (rec) {
        if (rec->comp && rec->comp->active_regions_ > 0) {
            rec->comp->active_regions_--;
        }
        free(rec);
    }
}

void Compositor::compositor_create_surface(struct wl_client *client, struct wl_resource *resource,
                                           uint32_t id) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    uint32_t ver = static_cast<uint32_t>(wl_resource_get_version(resource));
    struct wl_resource *surf = wl_resource_create(client, &wl_surface_interface,
                                                  static_cast<int>(ver), id);
    if (!surf) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *rec = static_cast<SurfaceRecord *>(calloc(1, sizeof(SurfaceRecord)));
    if (!rec) {
        wl_resource_destroy(surf);
        wl_client_post_no_memory(client);
        return;
    }
    rec->comp = self;
    self->active_surfaces_++;
    wl_resource_set_implementation(surf, get_surface_impl(), rec,
                                   &Compositor::on_surface_resource_destroy);
}

void Compositor::compositor_create_region(struct wl_client *client, struct wl_resource *resource,
                                          uint32_t id) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    uint32_t ver = static_cast<uint32_t>(wl_resource_get_version(resource));
    struct wl_resource *reg =
        wl_resource_create(client, &wl_region_interface, static_cast<int>(ver), id);
    if (!reg) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *rec = static_cast<RegionRecord *>(calloc(1, sizeof(RegionRecord)));
    if (!rec) {
        wl_resource_destroy(reg);
        wl_client_post_no_memory(client);
        return;
    }
    rec->comp = self;
    self->active_regions_++;
    wl_resource_set_implementation(reg, get_region_impl(), rec,
                                   &Compositor::on_region_resource_destroy);
}

void Compositor::bind_compositor(struct wl_client *client, void *data, uint32_t version,
                                 uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 4u ? version : 4u;
    struct wl_resource *res = wl_resource_create(client, &wl_compositor_interface,
                                                 static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct wl_compositor_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.create_surface = &Compositor::compositor_create_surface;
        impl.create_region = &Compositor::compositor_create_region;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

void Compositor::on_output_resource_destroy(struct wl_resource *resource) {
    auto *node = static_cast<OutputClientNode *>(wl_resource_get_user_data(resource));
    if (node) {
        wl_list_remove(&node->link);
        free(node);
    }
}

void Compositor::bind_output(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 4u ? version : 4u;
    struct wl_resource *res =
        wl_resource_create(client, &wl_output_interface, static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<OutputClientNode *>(calloc(1, sizeof(OutputClientNode)));
    if (!node) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    node->resource = res;
    wl_list_insert(&self->output_clients_, &node->link);
    wl_resource_set_implementation(res, get_output_impl(), node,
                                   &Compositor::on_output_resource_destroy);
    self->send_output_info(res, true);
}

} // namespace comp
