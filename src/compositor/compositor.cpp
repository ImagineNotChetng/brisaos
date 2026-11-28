#include "compositor.hpp"

#include <errno.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-protocol.h>

namespace comp {

namespace {

constexpr gfx::Color BACKDROP_COLOR = gfx::Color::rgb(18, 28, 46); /* #121c2e */

uint32_t monotonic_ms() {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    uint64_t ms = static_cast<uint64_t>(ts.tv_sec) * 1000ull +
                  static_cast<uint64_t>(ts.tv_nsec) / 1000000ull;
    return static_cast<uint32_t>(ms);
}

/* Clamps an int64 [x0, x1) x [y0, y1) box to [0, max_w) x [0, max_h). */
gfx::Rect clamp_box(int64_t x0, int64_t y0, int64_t x1, int64_t y1, int32_t max_w, int32_t max_h) {
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > max_w) {
        x1 = max_w;
    }
    if (y1 > max_h) {
        y1 = max_h;
    }
    if (x1 <= x0 || y1 <= y0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{
        static_cast<int32_t>(x0),
        static_cast<int32_t>(y0),
        static_cast<int32_t>(x1 - x0),
        static_cast<int32_t>(y1 - y0),
    };
}

gfx::Rect rect_union(const gfx::Rect &a, const gfx::Rect &b) {
    if (a.empty()) {
        return b;
    }
    if (b.empty()) {
        return a;
    }
    int64_t x0 = a.x < b.x ? a.x : b.x;
    int64_t y0 = a.y < b.y ? a.y : b.y;
    int64_t x1 = a.right() > b.right() ? a.right() : b.right();
    int64_t y1 = a.bottom() > b.bottom() ? a.bottom() : b.bottom();
    return gfx::Rect{
        static_cast<int32_t>(x0),
        static_cast<int32_t>(y0),
        static_cast<int32_t>(x1 - x0),
        static_cast<int32_t>(y1 - y0),
    };
}

void output_release(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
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
      full_repaint_remaining_(0),
      last_sw_cursor_rect_{0, 0, 0, 0},
      cursor_dirty_(false),
      initialized_(false),
      running_(false),
      dirty_(false),
      flip_pending_(false),
      verbose_(false),
      exit_rc_(0),
      active_clients_(0),
      total_clients_(0),
      active_surfaces_(0),
      mapped_surfaces_(0),
      active_regions_(0),
      committed_buffers_(0),
      total_frames_rendered_(0),
      total_damaged_pixels_(0),
      last_frame_damaged_pixels_(0),
      last_frame_backdrop_pixels_(0),
      last_frame_drawn_surfaces_(0),
      next_surface_id_(1),
      next_surface_slot_(0) {
    memset(&input_, 0, sizeof(input_));
    input_.hotplug_fd = -1;
    memset(&client_created_hook_, 0, sizeof(client_created_hook_));
    wl_list_init(&output_clients_);
    wl_list_init(&surfaces_);
    wl_list_init(&inflight_frame_callbacks_);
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
    wl_list_init(&surfaces_);
    wl_list_init(&inflight_frame_callbacks_);
    client_created_hook_.comp = this;
    client_created_hook_.listener.notify = &Compositor::on_client_created;
    wl_display_add_client_created_listener(display_, &client_created_hook_.listener);
    client_listener_added_ = true;

    compositor_global_ =
        wl_global_create(display_, &wl_compositor_interface, 4, this, &Compositor::bind_compositor);
    output_global_ =
        wl_global_create(display_, &wl_output_interface, 4, this, &Compositor::bind_output);
    if (!compositor_global_ || !output_global_ || wl_display_init_shm(display_) < 0) {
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
    flip_pending_ = false;
    exit_rc_ = 0;
    last_sw_cursor_rect_ = cursor_screen_rect();
    cursor_dirty_ = false;
    damage_all();
    return true;
}

gfx::Rect Compositor::output_rect() const {
    if (!output_.valid()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    OutputInfo info = output_.info();
    return gfx::Rect{0, 0, info.width, info.height};
}

gfx::Rect Compositor::surface_rect(const SurfaceRecord *surf) const {
    if (!surf || !surf->mapped || surf->width <= 0 || surf->height <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{surf->x, surf->y, surf->width, surf->height};
}

gfx::Rect Compositor::cursor_screen_rect() const {
    if (!cursor_.visible() || cursor_.using_hardware() || !cursor_.sprite().valid()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    const gfx::CursorSprite &sp = cursor_.sprite();
    return gfx::Rect{cursor_.x() - sp.hot_x, cursor_.y() - sp.hot_y, sp.width, sp.height};
}

void Compositor::add_damage_rect(const gfx::Rect &r) {
    gfx::Rect clipped = r.intersect(output_rect());
    if (clipped.empty()) {
        return;
    }
    pending_damage_.add(clipped);
    dirty_ = true;
}

void Compositor::damage_all() {
    gfx::Rect full = output_rect();
    full_repaint_remaining_ = 2;
    prev_damage_.clear();
    pending_damage_.clear();
    if (!full.empty()) {
        pending_damage_.add(full);
        dirty_ = true;
    }
}

Compositor::SurfaceRecord *Compositor::find_surface_by_id(uint32_t id) const {
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if (surf->id == id) {
            return surf;
        }
    }
    return nullptr;
}

uint32_t Compositor::mapped_surface_id_at(size_t z_index) const {
    size_t idx = 0;
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if (!surf->mapped) {
            continue;
        }
        if (idx == z_index) {
            return surf->id;
        }
        idx++;
    }
    return 0;
}

void Compositor::raise_surface(SurfaceRecord *surf) {
    if (!surf || surfaces_.prev == &surf->link) {
        return;
    }
    wl_list_remove(&surf->link);
    wl_list_insert(surfaces_.prev, &surf->link);
    if (surf->mapped) {
        add_damage_rect(surface_rect(surf));
    }
}

void Compositor::lower_surface(SurfaceRecord *surf) {
    if (!surf || surfaces_.next == &surf->link) {
        return;
    }
    wl_list_remove(&surf->link);
    wl_list_insert(&surfaces_, &surf->link);
    if (surf->mapped) {
        add_damage_rect(surface_rect(surf));
    }
}

void Compositor::move_surface(SurfaceRecord *surf, int32_t x, int32_t y) {
    if (!surf) {
        return;
    }
    if (surf->placed && surf->x == x && surf->y == y) {
        return;
    }
    gfx::Rect old_rect = surface_rect(surf);
    surf->x = x;
    surf->y = y;
    surf->placed = true;
    if (surf->mapped) {
        add_damage_rect(old_rect);
        add_damage_rect(surface_rect(surf));
    }
}

bool Compositor::raise_surface_by_id(uint32_t surface_id) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf) {
        return false;
    }
    raise_surface(surf);
    return true;
}

bool Compositor::lower_surface_by_id(uint32_t surface_id) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf) {
        return false;
    }
    lower_surface(surf);
    return true;
}

bool Compositor::move_surface_by_id(uint32_t surface_id, int32_t x, int32_t y) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf) {
        return false;
    }
    move_surface(surf, x, y);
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
    pending_damage_.clear();
    prev_damage_.clear();
    full_repaint_remaining_ = 0;
    last_sw_cursor_rect_ = gfx::Rect{0, 0, 0, 0};
    cursor_dirty_ = false;
    active_clients_ = 0;
    active_surfaces_ = 0;
    mapped_surfaces_ = 0;
    active_regions_ = 0;
    total_frames_rendered_ = 0;
    total_damaged_pixels_ = 0;
    last_frame_damaged_pixels_ = 0;
    last_frame_backdrop_pixels_ = 0;
    last_frame_drawn_surfaces_ = 0;
    next_surface_id_ = 1;
    next_surface_slot_ = 0;
    wl_list_init(&surfaces_);
    wl_list_init(&inflight_frame_callbacks_);
    socket_name_[0] = '\0';
}

void Compositor::finish_frame() {
    uint32_t now_ms = monotonic_ms();
    struct wl_list to_fire;
    wl_list_init(&to_fire);
    wl_list_insert_list(&to_fire, &inflight_frame_callbacks_);
    wl_list_init(&inflight_frame_callbacks_);

    FrameCallbackNode *cb = nullptr;
    FrameCallbackNode *tmp = nullptr;
    wl_list_for_each_safe(cb, tmp, &to_fire, link) {
        struct wl_resource *res = cb->resource;
        wl_callback_send_done(res, now_ms);
        wl_resource_destroy(res);
    }

    if (verbose_) {
        OutputInfo after = output_.info();
        printf("[FRAME] flips=%llu pos=%d,%d clients=%zu surfaces=%zu dmg=%llu\n",
               static_cast<unsigned long long>(after.flip_count), cursor_.x(), cursor_.y(),
               active_clients_, mapped_surfaces_,
               static_cast<unsigned long long>(last_frame_damaged_pixels_));
        fflush(stdout);
    }
}

bool Compositor::render_frame() {
    if (!initialized_ || flip_pending_) {
        return false;
    }

    gfx::Rect full_rect = output_rect();
    if (full_rect.empty()) {
        return false;
    }

    /* Fold coalesced software cursor movement into scene damage once per frame. */
    if (cursor_dirty_) {
        gfx::Rect cur = cursor_screen_rect();
        if (!last_sw_cursor_rect_.empty()) {
            pending_damage_.add(last_sw_cursor_rect_.intersect(full_rect));
        }
        if (!cur.empty()) {
            pending_damage_.add(cur.intersect(full_rect));
        }
        last_sw_cursor_rect_ = cur;
        cursor_dirty_ = false;
    }

    Region scene_damage = pending_damage_;
    scene_damage.intersect_rect(full_rect);

    /* Double-buffered swapchain (buffer age = 2): back buffer needs prev_damage U scene_damage. */
    Region repaint;
    if (full_repaint_remaining_ > 0) {
        repaint.add(full_rect);
    } else {
        repaint = scene_damage;
        repaint.union_with(prev_damage_);
        repaint.intersect_rect(full_rect);
    }

    if (!output_.begin_frame()) {
        return false;
    }

    uint64_t backdrop_px = 0;
    uint64_t drawn_surfaces = 0;

    if (!repaint.empty()) {
        /* Top-to-bottom visibility pass: compute per-surface clipped damage and cull occluded areas. */
        Region visible = repaint;
        SurfaceRecord *surf = nullptr;
        wl_list_for_each_reverse(surf, &surfaces_, link) {
            surf->render_clip.clear();
            if (!surf->mapped || !surf->texture || visible.empty()) {
                continue;
            }
            gfx::Rect srect = surface_rect(surf);
            if (srect.empty()) {
                continue;
            }
            surf->render_clip = visible;
            surf->render_clip.intersect_rect(srect);
            if (surf->render_clip.empty()) {
                continue;
            }
            if (surf->format == BufferFormat::Xrgb8888) {
                visible.subtract(srect, true);
            } else if (!surf->opaque_region.empty()) {
                Region op = surf->opaque_region;
                op.intersect_rect(gfx::Rect{0, 0, srect.w, srect.h});
                op.translate(srect.x, srect.y);
                visible.subtract_region(op, true);
            }
        }

        /* Paint only visible (unoccluded) damaged backdrop regions. */
        backdrop_px = visible.area();
        for (size_t i = 0; i < visible.count(); i++) {
            output_.fill_rect(visible.rects()[i], BACKDROP_COLOR);
        }

        /* Composite visible surface slices bottom-to-top with alpha blending. */
        wl_list_for_each(surf, &surfaces_, link) {
            if (!surf->mapped || !surf->texture || surf->render_clip.empty()) {
                continue;
            }
            drawn_surfaces++;
            for (size_t i = 0; i < surf->render_clip.count(); i++) {
                output_.blit_texture(surf->texture, surf->x, surf->y, &surf->render_clip.rects()[i]);
            }
        }

        /* Draw software cursor clipped strictly to repainted rects to avoid shadow double-blending. */
        if (!cursor_.using_hardware()) {
            gfx::Rect crect = cursor_screen_rect();
            if (!crect.empty()) {
                for (size_t i = 0; i < repaint.count(); i++) {
                    gfx::Rect cclip = repaint.rects()[i].intersect(crect);
                    if (!cclip.empty()) {
                        output_.draw_cursor(cursor_, &cclip);
                    }
                }
            }
        }
    }

    /* Snapshot callbacks committed before this frame so they fire when this flip completes. */
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if (!wl_list_empty(&surf->committed_frame_callbacks)) {
            wl_list_insert_list(inflight_frame_callbacks_.prev, &surf->committed_frame_callbacks);
            wl_list_init(&surf->committed_frame_callbacks);
        }
    }

    bool pending = false;
    if (!output_.present(repaint.rects(), repaint.count(), &pending)) {
        printf("[ERR] compositor: output present failed: %s\n", strerror(errno));
        return false;
    }

    if (full_repaint_remaining_ > 0) {
        full_repaint_remaining_--;
    }
    prev_damage_ = scene_damage;
    pending_damage_.clear();

    uint64_t dmg_px = repaint.area();
    total_frames_rendered_++;
    last_frame_damaged_pixels_ = dmg_px;
    total_damaged_pixels_ += dmg_px;
    last_frame_backdrop_pixels_ = backdrop_px;
    last_frame_drawn_surfaces_ = drawn_surfaces;

    dirty_ = false;
    flip_pending_ = pending;

    if (!flip_pending_) {
        finish_frame();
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
            cursor_dirty_ = true;
            dirty_ = true;
        }
        break;
    }
    case GFX_INPUT_POINTER_ABS: {
        int32_t ox = cursor_.x();
        int32_t oy = cursor_.y();
        cursor_.move_to(ev.x, ev.y);
        if ((cursor_.x() != ox || cursor_.y() != oy) && !cursor_.using_hardware()) {
            cursor_dirty_ = true;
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
    last_sw_cursor_rect_ = cursor_screen_rect();
    cursor_dirty_ = false;
    damage_all();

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
    s.mapped_surfaces = mapped_surfaces_;
    s.active_regions = active_regions_;
    s.committed_buffers = committed_buffers_;
    s.flip_count = output_.valid() ? output_.info().flip_count : 0;
    s.total_frames_rendered = total_frames_rendered_;
    s.total_damaged_pixels = total_damaged_pixels_;
    s.last_frame_damaged_pixels = last_frame_damaged_pixels_;
    s.last_frame_backdrop_pixels = last_frame_backdrop_pixels_;
    s.last_frame_drawn_surfaces = last_frame_drawn_surfaces_;
    return s;
}

int Compositor::on_drm_readable(int fd, uint32_t mask, void *data) {
    (void)fd;
    (void)mask;
    auto *self = static_cast<Compositor *>(data);
    if (self->output_.handle_page_flip()) {
        self->flip_pending_ = false;
        self->finish_frame();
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

void Compositor::place_surface_default(SurfaceRecord *surf) {
    OutputInfo info = output_.info();
    if (mapped_surfaces_ == 0) {
        next_surface_slot_ = 0;
    }
    int32_t slot = next_surface_slot_++;
    int32_t max_off_x = info.width > 192 ? (info.width - 192) : 1;
    int32_t max_off_y = info.height > 192 ? (info.height - 192) : 1;
    int32_t off_x = (slot * 48) % max_off_x;
    int32_t off_y = (slot * 36) % max_off_y;
    int32_t base_x = info.width > 128 ? 64 : 0;
    int32_t base_y = info.height > 128 ? 64 : 0;
    surf->x = base_x + off_x;
    surf->y = base_y + off_y;
    surf->placed = true;
}

void Compositor::detach_pending_buffer(SurfaceRecord *surf) {
    if (surf && surf->pending_buffer) {
        wl_list_remove(&surf->pending_buffer_destroy.link);
        wl_list_init(&surf->pending_buffer_destroy.link);
        surf->pending_buffer = nullptr;
    }
}

void Compositor::unmap_surface(SurfaceRecord *surf) {
    if (!surf) {
        return;
    }
    gfx::Rect old_rect = surface_rect(surf);
    if (surf->texture) {
        output_.destroy_texture(surf->texture);
        surf->texture = nullptr;
    }
    surf->width = 0;
    surf->height = 0;
    if (surf->mapped) {
        surf->mapped = false;
        if (mapped_surfaces_ > 0) {
            mapped_surfaces_--;
        }
        add_damage_rect(old_rect);
    }
}

bool Compositor::import_surface_buffer(SurfaceRecord *surf, struct wl_resource *buf_res, int32_t dx,
                                       int32_t dy, bool opaque_changed) {
    struct wl_client *client = wl_resource_get_client(surf->resource);
    struct wl_shm_buffer *shm = wl_shm_buffer_get(buf_res);
    if (!shm) {
        /* Future 8.14: import linux-dmabuf-v1 buffers via output_.import_dmabuf() here. */
        wl_client_post_implementation_error(client, "unsupported wl_buffer type");
        return false;
    }

    int32_t w = wl_shm_buffer_get_width(shm);
    int32_t h = wl_shm_buffer_get_height(shm);
    int32_t stride = wl_shm_buffer_get_stride(shm);
    uint32_t wl_fmt = wl_shm_buffer_get_format(shm);

    BufferFormat fmt = BufferFormat::Argb8888;
    if (wl_fmt == WL_SHM_FORMAT_ARGB8888) {
        fmt = BufferFormat::Argb8888;
    } else if (wl_fmt == WL_SHM_FORMAT_XRGB8888) {
        fmt = BufferFormat::Xrgb8888;
    } else {
        wl_resource_post_error(buf_res, WL_SHM_ERROR_INVALID_FORMAT, "unsupported shm format 0x%x",
                               wl_fmt);
        return false;
    }

    if (w <= 0 || h <= 0 || w > MAX_SURFACE_DIM || h > MAX_SURFACE_DIM ||
        static_cast<uint64_t>(w) * static_cast<uint64_t>(h) > MAX_SURFACE_PIXELS) {
        wl_resource_post_error(surf->resource, WL_SURFACE_ERROR_INVALID_SIZE,
                               "invalid buffer size %dx%d", w, h);
        return false;
    }
    if (static_cast<int64_t>(stride) < static_cast<int64_t>(w) * 4) {
        wl_resource_post_error(buf_res, WL_SHM_ERROR_INVALID_STRIDE,
                               "invalid stride %d for width %d", stride, w);
        return false;
    }
    if ((w % surf->scale) != 0 || (h % surf->scale) != 0) {
        wl_resource_post_error(surf->resource, WL_SURFACE_ERROR_INVALID_SIZE,
                               "buffer size %dx%d not divisible by scale %d", w, h, surf->scale);
        return false;
    }

    bool was_mapped = surf->mapped;
    gfx::Rect old_rect = surface_rect(surf);

    bool same_layout =
        (surf->texture != nullptr && surf->width == w && surf->height == h && surf->format == fmt);
    bool has_explicit_damage =
        surf->pending_surface_damage.active || surf->pending_buffer_damage.active;
    gfx::Rect damage_rect{0, 0, w, h};
    const gfx::Rect *damage_ptr = nullptr;
    bool skip_upload = false;

    if (same_layout && has_explicit_damage) {
        gfx::Rect s_dmg{0, 0, 0, 0};
        if (surf->pending_surface_damage.active) {
            int64_t sc = static_cast<int64_t>(surf->scale);
            s_dmg = clamp_box(surf->pending_surface_damage.x0 * sc,
                              surf->pending_surface_damage.y0 * sc,
                              surf->pending_surface_damage.x1 * sc,
                              surf->pending_surface_damage.y1 * sc, w, h);
        }
        gfx::Rect b_dmg{0, 0, 0, 0};
        if (surf->pending_buffer_damage.active) {
            b_dmg = clamp_box(surf->pending_buffer_damage.x0, surf->pending_buffer_damage.y0,
                              surf->pending_buffer_damage.x1, surf->pending_buffer_damage.y1, w, h);
        }
        damage_rect = rect_union(s_dmg, b_dmg);
        if (damage_rect.empty()) {
            skip_upload = true;
        } else {
            damage_ptr = &damage_rect;
        }
    }

    SurfaceTexture new_tex = surf->texture;
    if (!skip_upload) {
        wl_shm_buffer_begin_access(shm);
        void *data = wl_shm_buffer_get_data(shm);
        new_tex = output_.upload_shm(surf->texture, data, w, h, static_cast<uint32_t>(stride), fmt,
                                     damage_ptr);
        wl_shm_buffer_end_access(shm);
        if (!new_tex) {
            wl_client_post_no_memory(client);
            return false;
        }
    }

    wl_buffer_send_release(buf_res);

    surf->texture = new_tex;
    surf->width = w;
    surf->height = h;
    surf->format = fmt;
    if (!surf->placed) {
        place_surface_default(surf);
    }
    surf->x += dx;
    surf->y += dy;
    if (!surf->mapped) {
        surf->mapped = true;
        mapped_surfaces_++;
    }
    committed_buffers_++;

    gfx::Rect new_rect = surface_rect(surf);
    bool moved_or_resized = (!was_mapped || old_rect.x != new_rect.x || old_rect.y != new_rect.y ||
                             old_rect.w != new_rect.w || old_rect.h != new_rect.h);
    if (moved_or_resized || !same_layout || !has_explicit_damage || opaque_changed) {
        if (was_mapped) {
            add_damage_rect(old_rect);
        }
        add_damage_rect(new_rect);
    } else if (!skip_upload) {
        add_damage_rect(
            gfx::Rect{surf->x + damage_rect.x, surf->y + damage_rect.y, damage_rect.w,
                      damage_rect.h});
    }

    if (verbose_) {
        printf("[COMP] shm commit %dx%d fmt=%s pos=%d,%d mapped=%zu\n", w, h,
               fmt == BufferFormat::Argb8888 ? "argb8888" : "xrgb8888", surf->x, surf->y,
               mapped_surfaces_);
        fflush(stdout);
    }
    return true;
}

void Compositor::on_pending_buffer_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    SurfaceRecord *surf = wl_container_of(listener, surf, pending_buffer_destroy);
    wl_list_remove(&surf->pending_buffer_destroy.link);
    wl_list_init(&surf->pending_buffer_destroy.link);
    surf->pending_buffer = nullptr;
}

void Compositor::on_frame_callback_destroy(struct wl_resource *resource) {
    auto *node = static_cast<FrameCallbackNode *>(wl_resource_get_user_data(resource));
    if (node) {
        wl_list_remove(&node->link);
        free(node);
    }
}

void Compositor::region_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::region_add(struct wl_client *client, struct wl_resource *resource, int32_t x,
                            int32_t y, int32_t width, int32_t height) {
    (void)client;
    auto *rec = static_cast<RegionRecord *>(wl_resource_get_user_data(resource));
    if (!rec || width <= 0 || height <= 0) {
        return;
    }
    rec->region.add_box(x, y, static_cast<int64_t>(x) + width, static_cast<int64_t>(y) + height);
}

void Compositor::region_subtract(struct wl_client *client, struct wl_resource *resource, int32_t x,
                                 int32_t y, int32_t width, int32_t height) {
    (void)client;
    auto *rec = static_cast<RegionRecord *>(wl_resource_get_user_data(resource));
    if (!rec || width <= 0 || height <= 0) {
        return;
    }
    gfx::Rect sub =
        Region::clamp_safe(x, y, static_cast<int64_t>(x) + width, static_cast<int64_t>(y) + height);
    rec->region.subtract(sub, false);
}

void Compositor::surface_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::surface_attach(struct wl_client *client, struct wl_resource *resource,
                                struct wl_resource *buffer, int32_t x, int32_t y) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf || !surf->comp) {
        return;
    }
    surf->comp->detach_pending_buffer(surf);
    surf->pending_buffer_attached = true;
    surf->pending_buffer = buffer;
    surf->pending_dx = x;
    surf->pending_dy = y;
    if (buffer) {
        surf->pending_buffer_destroy.notify = &Compositor::on_pending_buffer_destroy;
        wl_resource_add_destroy_listener(buffer, &surf->pending_buffer_destroy);
    }
}

void Compositor::surface_damage(struct wl_client *client, struct wl_resource *resource, int32_t x,
                                int32_t y, int32_t width, int32_t height) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    surf->pending_surface_damage.add(x, y, width, height);
}

void Compositor::surface_frame(struct wl_client *client, struct wl_resource *resource,
                               uint32_t callback) {
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    struct wl_resource *cb = wl_resource_create(client, &wl_callback_interface, 1, callback);
    if (!cb) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<FrameCallbackNode *>(calloc(1, sizeof(FrameCallbackNode)));
    if (!node) {
        wl_resource_destroy(cb);
        wl_client_post_no_memory(client);
        return;
    }
    node->resource = cb;
    wl_list_insert(surf->pending_frame_callbacks.prev, &node->link);
    wl_resource_set_implementation(cb, nullptr, node, &Compositor::on_frame_callback_destroy);
}

void Compositor::surface_set_opaque_region(struct wl_client *client, struct wl_resource *resource,
                                           struct wl_resource *region) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    if (!region) {
        surf->pending_opaque_region.clear();
        return;
    }
    auto *rec = static_cast<RegionRecord *>(wl_resource_get_user_data(region));
    if (rec) {
        surf->pending_opaque_region = rec->region;
    }
}

void Compositor::surface_set_input_region(struct wl_client *client, struct wl_resource *resource,
                                          struct wl_resource *region) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    if (!region) {
        surf->pending_has_input_region = false;
        surf->pending_input_region.clear();
        return;
    }
    auto *rec = static_cast<RegionRecord *>(wl_resource_get_user_data(region));
    if (rec) {
        surf->pending_has_input_region = true;
        surf->pending_input_region = rec->region;
    }
}

void Compositor::surface_commit(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf || !surf->comp) {
        return;
    }
    Compositor *self = surf->comp;
    surf->scale = surf->pending_scale;
    surf->transform = surf->pending_transform;

    bool opaque_changed = !surf->opaque_region.equals(surf->pending_opaque_region);
    surf->opaque_region = surf->pending_opaque_region;
    surf->has_input_region = surf->pending_has_input_region;
    surf->input_region = surf->pending_input_region;

    if (!wl_list_empty(&surf->pending_frame_callbacks)) {
        wl_list_insert_list(surf->committed_frame_callbacks.prev, &surf->pending_frame_callbacks);
        wl_list_init(&surf->pending_frame_callbacks);
    }

    if (surf->pending_buffer_attached) {
        struct wl_resource *buf_res = surf->pending_buffer;
        int32_t dx = surf->pending_dx;
        int32_t dy = surf->pending_dy;
        self->detach_pending_buffer(surf);
        surf->pending_buffer_attached = false;
        surf->pending_dx = 0;
        surf->pending_dy = 0;

        if (!buf_res) {
            self->unmap_surface(surf);
        } else {
            self->import_surface_buffer(surf, buf_res, dx, dy, opaque_changed);
        }
    } else if (surf->mapped) {
        if (opaque_changed) {
            self->add_damage_rect(self->surface_rect(surf));
        } else if (surf->pending_surface_damage.active || surf->pending_buffer_damage.active) {
            gfx::Rect s_dmg{0, 0, 0, 0};
            if (surf->pending_surface_damage.active) {
                int64_t sc = static_cast<int64_t>(surf->scale);
                s_dmg = clamp_box(surf->pending_surface_damage.x0 * sc,
                                  surf->pending_surface_damage.y0 * sc,
                                  surf->pending_surface_damage.x1 * sc,
                                  surf->pending_surface_damage.y1 * sc, surf->width, surf->height);
            }
            gfx::Rect b_dmg{0, 0, 0, 0};
            if (surf->pending_buffer_damage.active) {
                b_dmg = clamp_box(surf->pending_buffer_damage.x0, surf->pending_buffer_damage.y0,
                                  surf->pending_buffer_damage.x1, surf->pending_buffer_damage.y1,
                                  surf->width, surf->height);
            }
            gfx::Rect combined = rect_union(s_dmg, b_dmg);
            if (!combined.empty()) {
                self->add_damage_rect(
                    gfx::Rect{surf->x + combined.x, surf->y + combined.y, combined.w, combined.h});
            }
        }
    }

    surf->pending_surface_damage.reset();
    surf->pending_buffer_damage.reset();

    if (!wl_list_empty(&surf->committed_frame_callbacks)) {
        self->dirty_ = true;
    }
}

void Compositor::surface_set_buffer_transform(struct wl_client *client,
                                              struct wl_resource *resource, int32_t transform) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    if (transform < WL_OUTPUT_TRANSFORM_NORMAL || transform > WL_OUTPUT_TRANSFORM_FLIPPED_270) {
        wl_resource_post_error(resource, WL_SURFACE_ERROR_INVALID_TRANSFORM,
                               "invalid buffer transform %d", transform);
        return;
    }
    surf->pending_transform = transform;
}

void Compositor::surface_set_buffer_scale(struct wl_client *client, struct wl_resource *resource,
                                          int32_t scale) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    if (scale <= 0) {
        wl_resource_post_error(resource, WL_SURFACE_ERROR_INVALID_SCALE,
                               "invalid buffer scale %d", scale);
        return;
    }
    surf->pending_scale = scale;
}

void Compositor::surface_damage_buffer(struct wl_client *client, struct wl_resource *resource,
                                       int32_t x, int32_t y, int32_t width, int32_t height) {
    (void)client;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    surf->pending_buffer_damage.add(x, y, width, height);
}

void Compositor::on_surface_resource_destroy(struct wl_resource *resource) {
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!surf) {
        return;
    }
    if (surf->comp) {
        surf->comp->detach_pending_buffer(surf);
        surf->comp->unmap_surface(surf);
        if (surf->comp->active_surfaces_ > 0) {
            surf->comp->active_surfaces_--;
        }
    }

    FrameCallbackNode *cb = nullptr;
    FrameCallbackNode *tmp = nullptr;
    wl_list_for_each_safe(cb, tmp, &surf->pending_frame_callbacks, link) {
        wl_resource_destroy(cb->resource);
    }
    wl_list_for_each_safe(cb, tmp, &surf->committed_frame_callbacks, link) {
        wl_resource_destroy(cb->resource);
    }

    wl_list_remove(&surf->link);
    free(surf);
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
    struct wl_resource *surf_res = wl_resource_create(client, &wl_surface_interface,
                                                      static_cast<int>(ver), id);
    if (!surf_res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *surf = static_cast<SurfaceRecord *>(calloc(1, sizeof(SurfaceRecord)));
    if (!surf) {
        wl_resource_destroy(surf_res);
        wl_client_post_no_memory(client);
        return;
    }
    surf->comp = self;
    surf->resource = surf_res;
    surf->id = self->next_surface_id_++;
    surf->pending_scale = 1;
    surf->pending_transform = WL_OUTPUT_TRANSFORM_NORMAL;
    surf->scale = 1;
    surf->transform = WL_OUTPUT_TRANSFORM_NORMAL;
    wl_list_init(&surf->pending_buffer_destroy.link);
    wl_list_init(&surf->pending_frame_callbacks);
    wl_list_init(&surf->committed_frame_callbacks);
    wl_list_insert(self->surfaces_.prev, &surf->link);
    self->active_surfaces_++;

    static struct wl_surface_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::surface_destroy;
        impl.attach = &Compositor::surface_attach;
        impl.damage = &Compositor::surface_damage;
        impl.frame = &Compositor::surface_frame;
        impl.set_opaque_region = &Compositor::surface_set_opaque_region;
        impl.set_input_region = &Compositor::surface_set_input_region;
        impl.commit = &Compositor::surface_commit;
        impl.set_buffer_transform = &Compositor::surface_set_buffer_transform;
        impl.set_buffer_scale = &Compositor::surface_set_buffer_scale;
        impl.damage_buffer = &Compositor::surface_damage_buffer;
        ready = true;
    }
    wl_resource_set_implementation(surf_res, &impl, surf,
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

    static struct wl_region_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::region_destroy;
        impl.add = &Compositor::region_add;
        impl.subtract = &Compositor::region_subtract;
        ready = true;
    }
    wl_resource_set_implementation(reg, &impl, rec, &Compositor::on_region_resource_destroy);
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
