#include "compositor.hpp"
#include "xkb_keymap.hpp"

#include <errno.h>
#include <fcntl.h>
#include <fractional-scale-v1-server-protocol.h>
#include <limits.h>
#include <linux-dmabuf-v1-server-protocol.h>
#include <wlr-layer-shell-unstable-v1-server-protocol.h>
#include <brisa-shell-v1-server-protocol.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <viewporter-server-protocol.h>
#include <wayland-server-protocol.h>

namespace comp {

namespace {

constexpr gfx::Color BACKDROP_COLOR = gfx::Color::rgb(18, 28, 46); /* #121c2e */
constexpr int32_t DEFAULT_REPEAT_RATE = 25;
constexpr int32_t DEFAULT_REPEAT_DELAY = 400;

inline int32_t logical_to_phys_coord(int32_t v, uint32_t scale_120) {
    if (scale_120 <= SCALE_100) {
        return v;
    }
    int64_t n = static_cast<int64_t>(v) * static_cast<int64_t>(scale_120);
    if (n >= 0) {
        return static_cast<int32_t>((n + 60) / 120);
    }
    return -static_cast<int32_t>((-n + 60) / 120);
}

inline int32_t phys_to_logical_dim(int32_t phys, uint32_t scale_120) {
    if (phys <= 0) {
        return 0;
    }
    if (scale_120 <= SCALE_100) {
        return phys;
    }
    int32_t d = static_cast<int32_t>(
        (static_cast<int64_t>(phys) * 120 + static_cast<int64_t>(scale_120) / 2) / scale_120);
    return d > 0 ? d : 1;
}

inline gfx::Rect logical_to_phys_rect(const gfx::Rect &r, uint32_t scale_120) {
    if (r.empty()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (scale_120 <= SCALE_100) {
        return r;
    }
    int32_t x0 = logical_to_phys_coord(r.x, scale_120);
    int32_t y0 = logical_to_phys_coord(r.y, scale_120);
    int32_t x1 = logical_to_phys_coord(r.x + r.w, scale_120);
    int32_t y1 = logical_to_phys_coord(r.y + r.h, scale_120);
    if (x1 <= x0 || y1 <= y0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{x0, y0, x1 - x0, y1 - y0};
}

inline gfx::Rect logical_damage_to_phys(const gfx::Rect &r, uint32_t scale_120, int32_t phys_w,
                                        int32_t phys_h) {
    if (r.empty() || phys_w <= 0 || phys_h <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (scale_120 <= SCALE_100) {
        return r.intersect(gfx::Rect{0, 0, phys_w, phys_h});
    }
    int64_t x0 = (static_cast<int64_t>(r.x) * scale_120) / 120 - 1;
    int64_t y0 = (static_cast<int64_t>(r.y) * scale_120) / 120 - 1;
    int64_t x1 = (static_cast<int64_t>(r.x + r.w) * scale_120 + 119) / 120 + 1;
    int64_t y1 = (static_cast<int64_t>(r.y + r.h) * scale_120 + 119) / 120 + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > phys_w) x1 = phys_w;
    if (y1 > phys_h) y1 = phys_h;
    if (x1 <= x0 || y1 <= y0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{static_cast<int32_t>(x0), static_cast<int32_t>(y0),
                     static_cast<int32_t>(x1 - x0), static_cast<int32_t>(y1 - y0)};
}

inline gfx::Rect logical_opaque_to_phys(const gfx::Rect &r, uint32_t scale_120) {
    if (r.empty()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (scale_120 <= SCALE_100) {
        return r;
    }
    int64_t x0 = (static_cast<int64_t>(r.x) * scale_120 + 119) / 120;
    int64_t y0 = (static_cast<int64_t>(r.y) * scale_120 + 119) / 120;
    int64_t x1 = (static_cast<int64_t>(r.x + r.w) * scale_120) / 120;
    int64_t y1 = (static_cast<int64_t>(r.y + r.h) * scale_120) / 120;
    if (x1 <= x0 || y1 <= y0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{static_cast<int32_t>(x0), static_cast<int32_t>(y0),
                     static_cast<int32_t>(x1 - x0), static_cast<int32_t>(y1 - y0)};
}

/* Scales a straight-alpha CursorSprite for HiDPI outputs (clamped to CURSOR_MAX_DIM = 64). */
gfx::CursorSprite scale_cursor_sprite(const gfx::CursorSprite &src, uint32_t scale_120) {
    if (scale_120 <= SCALE_100 || !src.valid()) {
        return src;
    }
    int32_t nw = logical_to_phys_coord(src.width, scale_120);
    int32_t nh = logical_to_phys_coord(src.height, scale_120);
    if (nw > gfx::CURSOR_MAX_DIM) nw = gfx::CURSOR_MAX_DIM;
    if (nh > gfx::CURSOR_MAX_DIM) nh = gfx::CURSOR_MAX_DIM;
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;

    gfx::CursorSprite dst;
    memset(&dst, 0, sizeof(dst));
    dst.width = nw;
    dst.height = nh;
    dst.hot_x = static_cast<int32_t>((static_cast<int64_t>(src.hot_x) * nw + src.width / 2) /
                                     src.width);
    dst.hot_y = static_cast<int32_t>((static_cast<int64_t>(src.hot_y) * nh + src.height / 2) /
                                     src.height);
    if (dst.hot_x < 0) dst.hot_x = 0;
    if (dst.hot_y < 0) dst.hot_y = 0;
    if (dst.hot_x >= nw) dst.hot_x = nw - 1;
    if (dst.hot_y >= nh) dst.hot_y = nh - 1;

    for (int32_t y = 0; y < nh; y++) {
        int32_t sy = static_cast<int32_t>((static_cast<int64_t>(y) * src.height) / nh);
        if (sy >= src.height) sy = src.height - 1;
        const uint32_t *srow = src.pixels + static_cast<size_t>(sy) * static_cast<size_t>(src.width);
        uint32_t *drow = dst.pixels + static_cast<size_t>(y) * static_cast<size_t>(nw);
        for (int32_t x = 0; x < nw; x++) {
            int32_t sx = static_cast<int32_t>((static_cast<int64_t>(x) * src.width) / nw);
            if (sx >= src.width) sx = src.width - 1;
            drow[x] = srow[sx];
        }
    }
    return dst;
}

/* Standard XKB modifier bit positions matching xkb_keymap.cpp modifier_map. */
constexpr uint32_t XKB_MOD_SHIFT = 1u << 0;
constexpr uint32_t XKB_MOD_LOCK = 1u << 1;
constexpr uint32_t XKB_MOD_CTRL = 1u << 2;
constexpr uint32_t XKB_MOD_MOD1 = 1u << 3;
constexpr uint32_t XKB_MOD_MOD2 = 1u << 4;
constexpr uint32_t XKB_MOD_MOD4 = 1u << 6;
constexpr uint32_t XKB_MOD_MOD5 = 1u << 7;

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

bool is_modifier_keycode(uint16_t code) {
    switch (code) {
    case KEY_LEFTSHIFT:
    case KEY_RIGHTSHIFT:
    case KEY_LEFTCTRL:
    case KEY_RIGHTCTRL:
    case KEY_LEFTALT:
    case KEY_RIGHTALT:
    case KEY_LEFTMETA:
    case KEY_RIGHTMETA:
    case KEY_CAPSLOCK:
    case KEY_NUMLOCK:
    case KEY_SCROLLLOCK:
        return true;
    default:
        return false;
    }
}

void send_pointer_frame(struct wl_resource *res) {
    if (wl_resource_get_version(res) >= WL_POINTER_FRAME_SINCE_VERSION) {
        wl_pointer_send_frame(res);
    }
}

/* Converts a premultiplied ARGB8888 pixel to straight-alpha ARGB8888 for gfx::CursorSprite. */
uint32_t unpremultiply_argb(uint32_t px) {
    uint32_t a = (px >> 24) & 0xffu;
    if (a == 0u) {
        return 0u;
    }
    if (a == 255u) {
        return px;
    }
    uint32_t r = (((px >> 16) & 0xffu) * 255u + a / 2u) / a;
    uint32_t g = (((px >> 8) & 0xffu) * 255u + a / 2u) / a;
    uint32_t b = ((px & 0xffu) * 255u + a / 2u) / a;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* Copies a small (<= 64x64) SHM buffer into a straight-alpha CursorSprite for set_cursor. */
gfx::CursorSprite *copy_cursor_sprite_from_shm(const void *src_pixels, int32_t w, int32_t h,
                                               uint32_t stride_bytes, BufferFormat fmt) {
    if (!src_pixels || w <= 0 || h <= 0 || w > gfx::CURSOR_MAX_DIM || h > gfx::CURSOR_MAX_DIM) {
        return nullptr;
    }
    auto *sp = static_cast<gfx::CursorSprite *>(calloc(1, sizeof(gfx::CursorSprite)));
    if (!sp) {
        return nullptr;
    }
    sp->width = w;
    sp->height = h;
    const auto *base = static_cast<const uint8_t *>(src_pixels);
    for (int32_t y = 0; y < h; y++) {
        const uint8_t *row = base + static_cast<size_t>(y) * stride_bytes;
        uint32_t *dst = sp->pixels + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; x++) {
            uint32_t px = 0;
            memcpy(&px, row + static_cast<size_t>(x) * sizeof(uint32_t), sizeof(px));
            dst[x] = (fmt == BufferFormat::Xrgb8888) ? (px | 0xff000000u) : unpremultiply_argb(px);
        }
    }
    return sp;
}

void output_release(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void touch_release(struct wl_client *client, struct wl_resource *resource) {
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

const struct wl_touch_interface *get_touch_impl() {
    static struct wl_touch_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.release = touch_release;
        ready = true;
    }
    return &impl;
}

constexpr uint32_t DMABUF_FOURCC_ARGB8888 = 0x34325241u; /* 'AR24' */
constexpr uint32_t DMABUF_FOURCC_XRGB8888 = 0x34325258u; /* 'XR24' */
constexpr uint64_t DMABUF_MOD_INVALID = 0x00ffffffffffffffULL;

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

Compositor::OutputSlot::OutputSlot()
    : comp(nullptr),
      id(0),
      slot_index(0),
      active(false),
      x(0),
      y(0),
      width(0),
      height(0),
      phys_width(0),
      phys_height(0),
      scale_120(SCALE_100),
      refresh_hz(60),
      mm_width(0),
      mm_height(0),
      out_cursor(1280, 800),
      cursor_attached(false),
      global(nullptr),
      full_repaint_remaining(0),
      last_sw_cursor_rect{0, 0, 0, 0},
      cursor_dirty(false),
      dirty(false),
      flip_pending(false) {
    memset(name, 0, sizeof(name));
    wl_list_init(&clients);
    wl_list_init(&xdg_outputs);
    wl_list_init(&inflight_frame_callbacks);
}

Compositor::Compositor()
    : output_count_(0),
      next_output_id_(1),
      cursor_mode_(gfx::CursorMode::Auto),
      cursor_(1280, 800),
      ptr_x_(0),
      ptr_y_(0),
      input_initialized_(false),
      display_(nullptr),
      loop_(nullptr),
      compositor_global_(nullptr),
      seat_global_(nullptr),
      xdg_wm_base_global_(nullptr),
      decoration_manager_global_(nullptr),
      xdg_output_manager_global_(nullptr),
      viewporter_global_(nullptr),
      fractional_scale_manager_global_(nullptr),
      layer_shell_global_(nullptr),
      foreign_toplevel_list_global_(nullptr),
      brisa_shell_global_(nullptr),
      session_lock_manager_global_(nullptr),
      workspace_manager_global_(nullptr),
      dmabuf_global_(nullptr),
      client_listener_added_(false),
      drm_source_count_(0),
      hotplug_source_count_(0),
      input_hotplug_source_(nullptr),
      input_source_count_(0),
      sigint_source_(nullptr),
      sigterm_source_(nullptr),
      sigusr1_source_(nullptr),
      sigusr2_source_(nullptr),
      timer_source_(nullptr),
      key_repeat_timer_(nullptr),
      snap_hover_timer_(nullptr),
      pointer_focus_(nullptr),
      keyboard_focus_(nullptr),
      pre_popup_keyboard_focus_(nullptr),
      pointer_enter_serial_(0),
      last_button_serial_(0),
      last_key_serial_(0),
      cursor_surface_(nullptr),
      cursor_hot_x_(0),
      cursor_hot_y_(0),
      cursor_client_controlled_(false),
      hovered_surface_(nullptr),
      drag_snap_zone_(SnapZone::None),
      drag_snap_preview_rect_{0, 0, 0, 0},
      snap_hover_surface_id_(0),
      snap_hover_active_(false),
      pressed_button_count_(0),
      pressed_key_count_(0),
      mod_lshift_(false),
      mod_rshift_(false),
      mod_lctrl_(false),
      mod_rctrl_(false),
      mod_lalt_(false),
      mod_ralt_(false),
      mod_lsuper_(false),
      mod_rsuper_(false),
      mod_caps_(false),
      mod_num_(false),
      mods_depressed_(0),
      mods_locked_(0),
      repeat_rate_(DEFAULT_REPEAT_RATE),
      repeat_delay_(DEFAULT_REPEAT_DELAY),
      repeat_key_(0),
      repeat_active_(false),
      key_repeat_ticks_(0),
      runtime_dir_{},
      socket_name_{},
      ctl_sock_fd_(-1),
      ctl_sock_source_(nullptr),
      ctl_sock_path_{},
      initialized_(false),
      running_(false),
      session_active_(true),
      open_evdev_(false),
      disable_ssd_(false),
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
    wl_list_init(&seat_resources_);
    wl_list_init(&pointer_resources_);
    wl_list_init(&keyboard_resources_);
    wl_list_init(&surfaces_);
    wl_list_init(&layer_surfaces_);
    wl_list_init(&foreign_list_clients_);
    wl_list_init(&foreign_handles_);
    wl_list_init(&shell_clients_);
    wl_list_init(&lock_surfaces_);
    wl_list_init(&workspace_clients_);
    wl_list_init(&workspace_handles_);
    wl_list_init(&popup_grabs_);
    memset(workspaces_, 0, sizeof(workspaces_));
    workspace_count_ = 0;
    active_workspace_id_ = 0;
    next_workspace_id_ = 1u;
    active_lock_ = nullptr;
    session_locked_ = false;
    show_desktop_active_ = false;
    super_tap_pending_ = false;
    alt_tab_active_ = false;
    next_foreign_gen_ = 1;
    memset(drm_sources_, 0, sizeof(drm_sources_));
    memset(hotplug_sources_, 0, sizeof(hotplug_sources_));
    memset(input_sources_, 0, sizeof(input_sources_));
    memset(&grab_, 0, sizeof(grab_));
    memset(pressed_buttons_, 0, sizeof(pressed_buttons_));
    memset(pressed_keys_, 0, sizeof(pressed_keys_));
    memset(runtime_dir_, 0, sizeof(runtime_dir_));
    memset(socket_name_, 0, sizeof(socket_name_));
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        outputs_[i].slot_index = static_cast<uint8_t>(i);
    }
}

Compositor::~Compositor() {
    destroy();
}

bool Compositor::init(Output output, const CompositorConfig &cfg, int32_t init_x, int32_t init_y,
                      uint32_t scale_120) {
    destroy();

    if (!output.valid()) {
        printf("[ERR] compositor: invalid output backend\n");
        return false;
    }
    if (scale_120 < SCALE_100 || scale_120 > 480u) {
        scale_120 = SCALE_100;
    }
    if (!ensure_runtime_dir(runtime_dir_, sizeof(runtime_dir_))) {
        printf("[ERR] compositor: failed to prepare XDG_RUNTIME_DIR: %s\n", strerror(errno));
        return false;
    }

    /* Abruptly disconnected Wayland clients must never kill the compositor with SIGPIPE. */
    signal(SIGPIPE, SIG_IGN);

    verbose_ = cfg.verbose;
    open_evdev_ = cfg.open_evdev;
    disable_ssd_ = cfg.disable_ssd;
    session_active_ = true;
    cursor_mode_ = cfg.cursor_mode;

    if (cfg.repeat_rate < 0) {
        repeat_rate_ = 0;
    } else if (cfg.repeat_rate > 0) {
        repeat_rate_ = cfg.repeat_rate;
    } else {
        repeat_rate_ = DEFAULT_REPEAT_RATE;
    }
    repeat_delay_ = cfg.repeat_delay > 0 ? cfg.repeat_delay : DEFAULT_REPEAT_DELAY;

    OutputInfo info = output.info();
    if (info.width <= 0 || info.height <= 0) {
        printf("[ERR] compositor: invalid output dimensions %dx%d\n", info.width, info.height);
        return false;
    }

    cursor_.set_shape(gfx::CursorShape::Arrow);
    cursor_.set_visible(true);

    if (cfg.open_evdev) {
        if (gfx_input_init(&input_, cfg.keymap_name, info.width, info.height) < 0) {
            printf("[ERR] compositor: failed to initialize evdev input: %s\n", strerror(errno));
            return false;
        }
    } else {
        gfx_input_init_empty(&input_, info.width, info.height);
        if (cfg.keymap_name && cfg.keymap_name[0]) {
            gfx_keymap_load_name(&input_.keymap, cfg.keymap_name);
        } else if (gfx_keymap_load_file(&input_.keymap, "share/keymaps/us.map") < 0) {
            gfx_keymap_load_name(&input_.keymap, "us");
        }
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

    wl_list_init(&seat_resources_);
    wl_list_init(&pointer_resources_);
    wl_list_init(&keyboard_resources_);
    wl_list_init(&surfaces_);
    wl_list_init(&layer_surfaces_);
    wl_list_init(&foreign_list_clients_);
    wl_list_init(&foreign_handles_);
    wl_list_init(&shell_clients_);
    wl_list_init(&lock_surfaces_);
    wl_list_init(&workspace_clients_);
    wl_list_init(&workspace_handles_);
    wl_list_init(&popup_grabs_);
    memset(workspaces_, 0, sizeof(workspaces_));
    workspace_count_ = 0;
    active_workspace_id_ = 0;
    next_workspace_id_ = 1u;
    active_lock_ = nullptr;
    session_locked_ = false;
    show_desktop_active_ = false;
    super_tap_pending_ = false;
    alt_tab_active_ = false;
    next_foreign_gen_ = 1;
    client_created_hook_.comp = this;
    client_created_hook_.listener.notify = &Compositor::on_client_created;
    wl_display_add_client_created_listener(display_, &client_created_hook_.listener);
    client_listener_added_ = true;

    compositor_global_ =
        wl_global_create(display_, &wl_compositor_interface, 4, this, &Compositor::bind_compositor);
    seat_global_ = wl_global_create(display_, &wl_seat_interface, 7, this, &Compositor::bind_seat);
    init_xdg_globals();
    init_layer_shell_globals();
    init_shell_proto_globals();
    init_session_lock_globals();
    init_workspace_globals();
    if (!compositor_global_ || !seat_global_ || !xdg_wm_base_global_ ||
        (!disable_ssd_ && !decoration_manager_global_) || !xdg_output_manager_global_ ||
        !viewporter_global_ ||
        !fractional_scale_manager_global_ || !layer_shell_global_ ||
        !foreign_toplevel_list_global_ || !brisa_shell_global_ ||
        !session_lock_manager_global_ || !workspace_manager_global_ ||
        wl_display_init_shm(display_) < 0) {
        printf("[ERR] compositor: failed to register core Wayland globals\n");
        destroy();
        return false;
    }
    if (output.supports_dmabuf()) {
        dmabuf_global_ = wl_global_create(display_, &zwp_linux_dmabuf_v1_interface, 3, this,
                                          &Compositor::bind_linux_dmabuf);
        if (!dmabuf_global_) {
            printf("[ERR] compositor: failed to register zwp_linux_dmabuf_v1 global\n");
            destroy();
            return false;
        }
    }

    if (cfg.use_listen_fd) {
        if (wl_display_add_socket_fd(display_, cfg.listen_fd) < 0) {
            printf("[ERR] compositor: wl_display_add_socket_fd(%d) failed\n", cfg.listen_fd);
            destroy();
            return false;
        }
        snprintf(socket_name_, sizeof(socket_name_), "%s",
                 cfg.socket_name && cfg.socket_name[0] ? cfg.socket_name : "wayland-0");
    } else if (cfg.socket_name && cfg.socket_name[0]) {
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

    if (input_.hotplug_fd >= 0) {
        input_hotplug_source_ = wl_event_loop_add_fd(loop_, input_.hotplug_fd, WL_EVENT_READABLE,
                                                     &Compositor::on_input_readable, this);
    }
    sync_input_sources();
    init_ctl_socket();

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

    key_repeat_timer_ = wl_event_loop_add_timer(loop_, &Compositor::on_key_repeat_timer, this);
    snap_hover_timer_ = wl_event_loop_add_timer(loop_, &Compositor::on_snap_hover_timer, this);
    if (!key_repeat_timer_ || !snap_hover_timer_) {
        printf("[ERR] compositor: failed to create compositor timers\n");
        destroy();
        return false;
    }

    initialized_ = true;
    running_ = true;
    exit_rc_ = 0;

    if (add_output(output, init_x, init_y, scale_120) == 0) {
        printf("[ERR] compositor: failed to initialize primary output (cursor plane or DRM fd)\n");
        destroy();
        return false;
    }

    int32_t log_w = phys_to_logical_dim(info.width, scale_120);
    int32_t log_h = phys_to_logical_dim(info.height, scale_120);
    set_pointer_position(init_x + log_w / 2, init_y + log_h / 2);
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active) {
            outputs_[i].last_sw_cursor_rect = output_cursor_local_rect(&outputs_[i]);
            outputs_[i].cursor_dirty = false;
            damage_output(&outputs_[i]);
        }
    }
    return true;
}

Compositor::OutputSlot *Compositor::first_active_output() {
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active) {
            return &outputs_[i];
        }
    }
    return nullptr;
}

const Compositor::OutputSlot *Compositor::first_active_output() const {
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active) {
            return &outputs_[i];
        }
    }
    return nullptr;
}

Compositor::OutputSlot *Compositor::find_output_by_id(uint32_t id) {
    if (id == 0) {
        return nullptr;
    }
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active && outputs_[i].id == id) {
            return &outputs_[i];
        }
    }
    return nullptr;
}

const Compositor::OutputSlot *Compositor::find_output_by_id(uint32_t id) const {
    if (id == 0) {
        return nullptr;
    }
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active && outputs_[i].id == id) {
            return &outputs_[i];
        }
    }
    return nullptr;
}

gfx::Rect Compositor::output_slot_rect(const OutputSlot *slot) const {
    if (!slot || !slot->active || slot->width <= 0 || slot->height <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{slot->x, slot->y, slot->width, slot->height};
}

gfx::Rect Compositor::desktop_bounds() const {
    gfx::Rect bounds{0, 0, 0, 0};
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active) {
            bounds = rect_union(bounds, output_slot_rect(&outputs_[i]));
        }
    }
    return bounds;
}

Compositor::OutputSlot *Compositor::output_at_point(int32_t x, int32_t y) {
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (!outputs_[i].active) {
            continue;
        }
        if (x >= outputs_[i].x && y >= outputs_[i].y && x < outputs_[i].x + outputs_[i].width &&
            y < outputs_[i].y + outputs_[i].height) {
            return &outputs_[i];
        }
    }
    return nullptr;
}

const Compositor::OutputSlot *Compositor::output_at_point(int32_t x, int32_t y) const {
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (!outputs_[i].active) {
            continue;
        }
        if (x >= outputs_[i].x && y >= outputs_[i].y && x < outputs_[i].x + outputs_[i].width &&
            y < outputs_[i].y + outputs_[i].height) {
            return &outputs_[i];
        }
    }
    return nullptr;
}

Compositor::OutputSlot *Compositor::output_for_surface(const SurfaceRecord *surf) {
    if (surf && surf->mapped && !surf->is_cursor && surf->width > 0 && surf->height > 0) {
        gfx::Rect srect = window_frame_rect(surf);
        if (srect.empty()) {
            srect = surface_rect(surf);
        }
        OutputSlot *best = nullptr;
        int64_t best_area = 0;
        for (size_t i = 0; i < MAX_OUTPUTS; i++) {
            if (!outputs_[i].active) {
                continue;
            }
            gfx::Rect inter = srect.intersect(output_slot_rect(&outputs_[i]));
            int64_t area = static_cast<int64_t>(inter.w) * static_cast<int64_t>(inter.h);
            if (area > best_area) {
                best_area = area;
                best = &outputs_[i];
            }
        }
        if (best) {
            return best;
        }
    }
    OutputSlot *under_ptr = output_at_point(ptr_x_, ptr_y_);
    return under_ptr ? under_ptr : first_active_output();
}

const Compositor::OutputSlot *Compositor::output_for_surface(const SurfaceRecord *surf) const {
    return const_cast<Compositor *>(this)->output_for_surface(surf);
}

Compositor::OutputSlot *Compositor::output_from_wl_resource(struct wl_resource *wl_output_res) {
    if (!wl_output_res) {
        return nullptr;
    }
    auto *node = static_cast<OutputResourceNode *>(wl_resource_get_user_data(wl_output_res));
    if (!node || node->comp != this || !node->slot || !node->slot->active) {
        return nullptr;
    }
    return node->slot;
}

void Compositor::clamp_point_to_outputs(int32_t x, int32_t y, int32_t *out_x,
                                        int32_t *out_y) const {
    if (output_at_point(x, y)) {
        *out_x = x;
        *out_y = y;
        return;
    }

    bool found = false;
    int32_t best_x = x;
    int32_t best_y = y;
    uint64_t best_d2 = UINT64_MAX;
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (!outputs_[i].active || outputs_[i].width <= 0 || outputs_[i].height <= 0) {
            continue;
        }
        int32_t min_x = outputs_[i].x;
        int32_t max_x = outputs_[i].x + outputs_[i].width - 1;
        int32_t min_y = outputs_[i].y;
        int32_t max_y = outputs_[i].y + outputs_[i].height - 1;
        int32_t cx = x < min_x ? min_x : (x > max_x ? max_x : x);
        int32_t cy = y < min_y ? min_y : (y > max_y ? max_y : y);
        int64_t dx = static_cast<int64_t>(x) - static_cast<int64_t>(cx);
        int64_t dy = static_cast<int64_t>(y) - static_cast<int64_t>(cy);
        uint64_t d2 = static_cast<uint64_t>(dx * dx) + static_cast<uint64_t>(dy * dy);
        if (!found || d2 < best_d2) {
            found = true;
            best_d2 = d2;
            best_x = cx;
            best_y = cy;
        }
    }
    *out_x = best_x;
    *out_y = best_y;
}

gfx::Rect Compositor::output_cursor_local_rect(const OutputSlot *slot) const {
    if (!slot || !slot->active || !slot->out_cursor.visible() ||
        slot->out_cursor.using_hardware() || !slot->out_cursor.sprite().valid()) {
        return gfx::Rect{0, 0, 0, 0};
    }
    const gfx::CursorSprite &sp = slot->out_cursor.sprite();
    return gfx::Rect{slot->out_cursor.x() - sp.hot_x, slot->out_cursor.y() - sp.hot_y, sp.width,
                     sp.height};
}

void Compositor::sync_output_cursors(bool sprite_changed) {
    if (!session_active_) {
        return;
    }
    const OutputSlot *owner = output_at_point(ptr_x_, ptr_y_);
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        OutputSlot *slot = &outputs_[i];
        if (!slot->active) {
            continue;
        }
        bool should_show = cursor_.visible() && (slot == owner);
        int32_t phys_lx = logical_to_phys_coord(ptr_x_ - slot->x, slot->scale_120);
        int32_t phys_ly = logical_to_phys_coord(ptr_y_ - slot->y, slot->scale_120);

        bool was_vis = slot->out_cursor.visible();
        int32_t old_lx = slot->out_cursor.x();
        int32_t old_ly = slot->out_cursor.y();

        if (sprite_changed) {
            gfx::CursorSprite scaled = scale_cursor_sprite(cursor_.sprite(), slot->scale_120);
            slot->out_cursor.set_sprite(scaled);
        }
        if (should_show) {
            slot->out_cursor.move_to(phys_lx, phys_ly);
        }
        if (was_vis != should_show) {
            slot->out_cursor.set_visible(should_show);
        }

        if (!slot->out_cursor.using_hardware()) {
            bool changed = sprite_changed || (was_vis != should_show) ||
                           (should_show && (old_lx != slot->out_cursor.x() ||
                                            old_ly != slot->out_cursor.y()));
            if (changed) {
                slot->cursor_dirty = true;
                slot->dirty = true;
            }
        }
    }
}

void Compositor::set_pointer_position(int32_t x, int32_t y) {
    int32_t cx = x;
    int32_t cy = y;
    clamp_point_to_outputs(x, y, &cx, &cy);
    ptr_x_ = cx;
    ptr_y_ = cy;

    gfx::Rect bb = desktop_bounds();
    int32_t bw = bb.right() > 1 ? static_cast<int32_t>(bb.right()) : 1;
    int32_t bh = bb.bottom() > 1 ? static_cast<int32_t>(bb.bottom()) : 1;
    cursor_.set_bounds(bw, bh);
    cursor_.move_to(cx >= 0 ? cx : 0, cy >= 0 ? cy : 0);
    sync_output_cursors(false);
}

void Compositor::update_desktop_bounds() {
    gfx::Rect bb = desktop_bounds();
    if (input_initialized_ && bb.w > 0 && bb.h > 0) {
        gfx_input_set_screen_size(&input_, bb.w, bb.h);
    }
    int32_t bw = bb.right() > 1 ? static_cast<int32_t>(bb.right()) : 1;
    int32_t bh = bb.bottom() > 1 ? static_cast<int32_t>(bb.bottom()) : 1;
    cursor_.set_bounds(bw, bh);
}

void Compositor::update_surface_outputs(SurfaceRecord *surf) {
    if (!surf || !surf->resource) {
        return;
    }
    gfx::Rect srect = is_surface_visible(surf) ? surface_rect(surf) : gfx::Rect{0, 0, 0, 0};
    struct wl_client *client = wl_resource_get_client(surf->resource);
    uint32_t new_mask = 0;

    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        uint32_t bit = 1u << i;
        bool was_in = (surf->entered_outputs_mask & bit) != 0;
        bool now_in = outputs_[i].active && !srect.empty() &&
                      !srect.intersect(output_slot_rect(&outputs_[i])).empty();
        if (now_in) {
            new_mask |= bit;
        }
        if (now_in != was_in && outputs_[i].active) {
            OutputResourceNode *node = nullptr;
            wl_list_for_each(node, &outputs_[i].clients, link) {
                if (wl_resource_get_client(node->resource) == client) {
                    if (now_in) {
                        wl_surface_send_enter(surf->resource, node->resource);
                    } else {
                        wl_surface_send_leave(surf->resource, node->resource);
                    }
                }
            }
        }
    }
    surf->entered_outputs_mask = new_mask;
    notify_surface_preferred_scale(surf);
}

uint32_t Compositor::preferred_scale_for_surface(const SurfaceRecord *surf) const {
    uint32_t best_scale = 0;
    if (surf && surf->entered_outputs_mask != 0) {
        for (size_t i = 0; i < MAX_OUTPUTS; i++) {
            if (outputs_[i].active && (surf->entered_outputs_mask & (1u << i)) != 0) {
                if (outputs_[i].scale_120 > best_scale) {
                    best_scale = outputs_[i].scale_120;
                }
            }
        }
    }
    if (best_scale == 0) {
        const OutputSlot *out = output_for_surface(surf);
        best_scale = out ? out->scale_120 : SCALE_100;
    }
    return best_scale >= SCALE_100 ? best_scale : SCALE_100;
}

void Compositor::notify_surface_preferred_scale(SurfaceRecord *surf) {
    if (!surf || !surf->fractional_scale || !surf->fractional_scale->resource) {
        return;
    }
    uint32_t pref = preferred_scale_for_surface(surf);
    if (pref != surf->last_preferred_scale_120) {
        surf->last_preferred_scale_120 = pref;
        wp_fractional_scale_v1_send_preferred_scale(surf->fractional_scale->resource, pref);
    }
}

bool Compositor::apply_surface_geometry(SurfaceRecord *surf, int32_t buf_w, int32_t buf_h) {
    if (!surf || buf_w <= 0 || buf_h <= 0) {
        return false;
    }
    if ((buf_w % surf->scale) != 0 || (buf_h % surf->scale) != 0) {
        wl_resource_post_error(surf->resource, WL_SURFACE_ERROR_INVALID_SIZE,
                               "buffer size %dx%d not divisible by scale %d", buf_w, buf_h,
                               surf->scale);
        return false;
    }

    int32_t base_w = buf_w / surf->scale;
    int32_t base_h = buf_h / surf->scale;
    gfx::Rect src_rect{0, 0, buf_w, buf_h};
    int32_t log_w = base_w;
    int32_t log_h = base_h;

    if (surf->vp_has_src) {
        int64_t end_x = static_cast<int64_t>(surf->vp_src_x) + static_cast<int64_t>(surf->vp_src_w);
        int64_t end_y = static_cast<int64_t>(surf->vp_src_y) + static_cast<int64_t>(surf->vp_src_h);
        int64_t max_x = static_cast<int64_t>(wl_fixed_from_int(base_w));
        int64_t max_y = static_cast<int64_t>(wl_fixed_from_int(base_h));
        if (surf->vp_src_x < 0 || surf->vp_src_y < 0 || surf->vp_src_w <= 0 ||
            surf->vp_src_h <= 0 || end_x > max_x || end_y > max_y) {
            struct wl_resource *err_res =
                surf->viewport ? surf->viewport->resource : surf->resource;
            wl_resource_post_error(err_res, WP_VIEWPORT_ERROR_OUT_OF_BUFFER,
                                   "viewport source rect exceeds buffer bounds");
            return false;
        }
        if (!surf->vp_has_dst) {
            if ((surf->vp_src_w & 0xff) != 0 || (surf->vp_src_h & 0xff) != 0) {
                struct wl_resource *err_res =
                    surf->viewport ? surf->viewport->resource : surf->resource;
                wl_resource_post_error(err_res, WP_VIEWPORT_ERROR_BAD_SIZE,
                                       "non-integer viewport source size without destination size");
                return false;
            }
            log_w = wl_fixed_to_int(surf->vp_src_w);
            log_h = wl_fixed_to_int(surf->vp_src_h);
        }

        int64_t sx0 = (static_cast<int64_t>(surf->vp_src_x) * surf->scale + 128) >> 8;
        int64_t sy0 = (static_cast<int64_t>(surf->vp_src_y) * surf->scale + 128) >> 8;
        int64_t sx1 = (end_x * surf->scale + 128) >> 8;
        int64_t sy1 = (end_y * surf->scale + 128) >> 8;
        if (sx0 < 0) sx0 = 0;
        if (sy0 < 0) sy0 = 0;
        if (sx1 > buf_w) sx1 = buf_w;
        if (sy1 > buf_h) sy1 = buf_h;
        if (sx1 <= sx0) sx1 = sx0 < buf_w ? sx0 + 1 : buf_w;
        if (sy1 <= sy0) sy1 = sy0 < buf_h ? sy0 + 1 : buf_h;
        src_rect = gfx::Rect{static_cast<int32_t>(sx0), static_cast<int32_t>(sy0),
                             static_cast<int32_t>(sx1 - sx0), static_cast<int32_t>(sy1 - sy0)};
    }

    if (surf->vp_has_dst) {
        log_w = surf->vp_dst_w;
        log_h = surf->vp_dst_h;
    }
    if (log_w <= 0 || log_h <= 0) {
        return false;
    }

    surf->buf_width = buf_w;
    surf->buf_height = buf_h;
    surf->src_rect = src_rect;
    surf->width = log_w;
    surf->height = log_h;
    return true;
}

void Compositor::update_all_surface_outputs() {
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        update_surface_outputs(surf);
    }
}

uint32_t Compositor::add_output(Output output, int32_t x, int32_t y, uint32_t scale_120) {
    if (!initialized_ || !output.valid()) {
        return 0;
    }
    if (scale_120 < SCALE_100 || scale_120 > 480u) {
        return 0;
    }

    OutputSlot *slot = nullptr;
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (!outputs_[i].active) {
            slot = &outputs_[i];
            slot->slot_index = static_cast<uint8_t>(i);
            break;
        }
    }
    if (!slot) {
        return 0;
    }

    OutputInfo info = output.info();
    if (info.width <= 0 || info.height <= 0) {
        return 0;
    }

    slot->comp = this;
    slot->id = next_output_id_++;
    slot->active = true;
    slot->backend = output;
    slot->x = x;
    slot->y = y;
    slot->phys_width = info.width;
    slot->phys_height = info.height;
    slot->scale_120 = scale_120;
    slot->width = phys_to_logical_dim(info.width, scale_120);
    slot->height = phys_to_logical_dim(info.height, scale_120);
    slot->work_area = gfx::Rect{slot->x, slot->y, slot->width, slot->height};
    slot->refresh_hz = info.refresh_hz > 0 ? info.refresh_hz : 60u;
    slot->mm_width = info.mm_width;
    slot->mm_height = info.mm_height;
    snprintf(slot->name, sizeof(slot->name), "%s", info.name[0] ? info.name : "OUT");

    slot->out_cursor.set_bounds(slot->phys_width, slot->phys_height);
    slot->out_cursor.set_sprite(scale_cursor_sprite(cursor_.sprite(), slot->scale_120));
    slot->out_cursor.set_visible(false);
    if (!slot->backend.attach_cursor(&slot->out_cursor, cursor_mode_)) {
        slot->active = false;
        slot->backend = Output();
        return 0;
    }
    slot->cursor_attached = true;

    wl_list_init(&slot->clients);
    wl_list_init(&slot->xdg_outputs);
    wl_list_init(&slot->inflight_frame_callbacks);
    slot->pending_damage.clear();
    slot->prev_damage.clear();
    slot->full_repaint_remaining = 0;
    slot->last_sw_cursor_rect = gfx::Rect{0, 0, 0, 0};
    slot->cursor_dirty = false;
    slot->dirty = false;
    slot->flip_pending = false;

    slot->global =
        wl_global_create(display_, &wl_output_interface, 4, slot, &Compositor::bind_output);
    if (!slot->global) {
        slot->backend.detach_cursor(&slot->out_cursor);
        slot->cursor_attached = false;
        slot->active = false;
        slot->backend = Output();
        return 0;
    }

    output_count_++;
    sync_output_fd_sources();
    update_desktop_bounds();
    sync_output_cursors(false);
    slot->last_sw_cursor_rect = output_cursor_local_rect(slot);
    slot->cursor_dirty = false;
    damage_output(slot);
    arrange_layer_surfaces(slot);
    update_all_surface_outputs();
    return slot->id;
}

bool Compositor::remove_output(uint32_t output_id) {
    if (!initialized_ || output_count_ <= 1) {
        return false;
    }
    OutputSlot *slot = find_output_by_id(output_id);
    if (!slot) {
        return false;
    }

    /* Fire any in-flight frame callbacks on this output so clients do not stall. */
    finish_output_frame(slot);
    close_layer_surfaces_for_output(slot);

    /* Notify mapped surfaces leaving this output before removing its resources. */
    uint32_t bit = 1u << slot->slot_index;
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if ((surf->entered_outputs_mask & bit) != 0) {
            struct wl_client *client = wl_resource_get_client(surf->resource);
            OutputResourceNode *node = nullptr;
            wl_list_for_each(node, &slot->clients, link) {
                if (wl_resource_get_client(node->resource) == client) {
                    wl_surface_send_leave(surf->resource, node->resource);
                }
            }
            surf->entered_outputs_mask &= ~bit;
        }
    }

    OutputResourceNode *onode = nullptr;
    OutputResourceNode *otmp = nullptr;
    wl_list_for_each_safe(onode, otmp, &slot->clients, link) {
        onode->slot = nullptr;
        wl_list_remove(&onode->link);
        wl_list_init(&onode->link);
    }

    XdgOutputNode *xnode = nullptr;
    XdgOutputNode *xtmp = nullptr;
    wl_list_for_each_safe(xnode, xtmp, &slot->xdg_outputs, link) {
        xnode->slot = nullptr;
        xnode->wl_output_resource = nullptr;
        wl_list_remove(&xnode->link);
        wl_list_init(&xnode->link);
    }

    if (slot->global) {
        wl_global_destroy(slot->global);
        slot->global = nullptr;
    }
    if (slot->cursor_attached) {
        slot->backend.detach_cursor(&slot->out_cursor);
        slot->cursor_attached = false;
    }
    slot->out_cursor.set_visible(false);
    slot->backend = Output();
    slot->active = false;
    slot->flip_pending = false;
    slot->dirty = false;
    slot->pending_damage.clear();
    slot->prev_damage.clear();
    output_count_--;

    sync_output_fd_sources();
    update_desktop_bounds();
    set_pointer_position(ptr_x_, ptr_y_);

    /* Relocate any visible window that fell completely outside all remaining monitors. */
    OutputSlot *fallback = first_active_output();
    if (fallback) {
        wl_list_for_each(surf, &surfaces_, link) {
            if (!is_surface_visible(surf)) {
                continue;
            }
            gfx::Rect frect = window_frame_rect(surf);
            bool visible_somewhere = false;
            for (size_t i = 0; i < MAX_OUTPUTS; i++) {
                if (outputs_[i].active && !frect.intersect(output_slot_rect(&outputs_[i])).empty()) {
                    visible_somewhere = true;
                    break;
                }
            }
            if (!visible_somewhere) {
                int32_t top_off = has_ssd(surf) ? SSD_TITLEBAR_HEIGHT : 0;
                move_surface(surf, fallback->x + 32, fallback->y + top_off + 32);
            }
        }
    }

    update_all_surface_outputs();
    arrange_all_layer_surfaces();
    update_pointer_focus(ptr_x_, ptr_y_, monotonic_ms(), false);
    damage_all();
    return true;
}

bool Compositor::set_output_position(uint32_t output_id, int32_t x, int32_t y) {
    if (!initialized_) {
        return false;
    }
    OutputSlot *slot = find_output_by_id(output_id);
    if (!slot) {
        return false;
    }
    if (slot->x == x && slot->y == y) {
        return true;
    }
    slot->x = x;
    slot->y = y;

    OutputResourceNode *node = nullptr;
    wl_list_for_each(node, &slot->clients, link) {
        send_output_info(slot, node->resource, false);
    }
    broadcast_xdg_output_info(slot);

    update_desktop_bounds();
    set_pointer_position(ptr_x_, ptr_y_);
    arrange_layer_surfaces(slot);
    update_all_surface_outputs();
    damage_all();
    return true;
}

bool Compositor::set_output_scale(uint32_t output_id, uint32_t scale_120) {
    if (!initialized_ || scale_120 < SCALE_100 || scale_120 > 480u) {
        return false;
    }
    OutputSlot *slot = find_output_by_id(output_id);
    if (!slot) {
        return false;
    }
    if (slot->scale_120 == scale_120) {
        return true;
    }
    slot->scale_120 = scale_120;
    slot->width = phys_to_logical_dim(slot->phys_width, scale_120);
    slot->height = phys_to_logical_dim(slot->phys_height, scale_120);
    slot->work_area = gfx::Rect{slot->x, slot->y, slot->width, slot->height};

    OutputResourceNode *node = nullptr;
    wl_list_for_each(node, &slot->clients, link) {
        send_output_info(slot, node->resource, false);
    }
    broadcast_xdg_output_info(slot);

    update_desktop_bounds();
    sync_output_cursors(true);
    set_pointer_position(ptr_x_, ptr_y_);
    update_all_surface_outputs();
    arrange_layer_surfaces(slot);

    /* Re-configure any maximized/fullscreen windows on this output to the new logical size. */
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if (!surf->xdg_surface || !surf->xdg_surface->toplevel ||
            output_for_surface(surf) != slot) {
            continue;
        }
        XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
        if (tl->fullscreen) {
            surf->x = slot->x;
            surf->y = slot->y;
            send_toplevel_configure(surf, slot->width, slot->height);
        } else if (tl->maximized) {
            gfx::Rect wa = output_work_area_rect(slot);
            int32_t top_off = has_ssd(surf) ? SSD_TITLEBAR_HEIGHT : 0;
            surf->x = wa.x;
            surf->y = wa.y + top_off;
            send_toplevel_configure(surf, wa.w, wa.h > top_off ? wa.h - top_off : 1);
        }
    }

    damage_all();
    return true;
}

OutputLayoutInfo Compositor::output_layout(size_t index) const {
    OutputLayoutInfo info{};
    size_t seen = 0;
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (!outputs_[i].active) {
            continue;
        }
        if (seen == index) {
            info.id = outputs_[i].id;
            info.x = outputs_[i].x;
            info.y = outputs_[i].y;
            info.width = outputs_[i].width;
            info.height = outputs_[i].height;
            info.phys_width = outputs_[i].phys_width;
            info.phys_height = outputs_[i].phys_height;
            info.scale_120 = outputs_[i].scale_120;
            info.refresh_hz = outputs_[i].refresh_hz;
            snprintf(info.name, sizeof(info.name), "%s", outputs_[i].name);
            return info;
        }
        seen++;
    }
    return info;
}

uint32_t Compositor::output_id_at_point(int32_t x, int32_t y) const {
    const OutputSlot *slot = output_at_point(x, y);
    return slot ? slot->id : 0;
}

gfx::Rect Compositor::surface_rect(const SurfaceRecord *surf) const {
    if (!surf || !surf->mapped || surf->is_cursor || surf->width <= 0 || surf->height <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{surf->x, surf->y, surf->width, surf->height};
}

void Compositor::add_damage_rect(const gfx::Rect &r) {
    if (r.empty()) {
        return;
    }
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        OutputSlot *slot = &outputs_[i];
        if (!slot->active) {
            continue;
        }
        gfx::Rect inter = r.intersect(output_slot_rect(slot));
        if (!inter.empty()) {
            gfx::Rect local{inter.x - slot->x, inter.y - slot->y, inter.w, inter.h};
            gfx::Rect phys =
                logical_damage_to_phys(local, slot->scale_120, slot->phys_width, slot->phys_height);
            if (!phys.empty()) {
                slot->pending_damage.add(phys);
                slot->dirty = true;
            }
        }
    }
}

void Compositor::damage_output(OutputSlot *slot) {
    if (!slot || !slot->active) {
        return;
    }
    slot->full_repaint_remaining = 2;
    slot->prev_damage.clear();
    slot->pending_damage.clear();
    if (slot->phys_width > 0 && slot->phys_height > 0) {
        slot->pending_damage.add(gfx::Rect{0, 0, slot->phys_width, slot->phys_height});
        slot->dirty = true;
    }
}

void Compositor::damage_all() {
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active) {
            damage_output(&outputs_[i]);
        }
    }
}

void Compositor::mark_cursor_dirty() {
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active && !outputs_[i].out_cursor.using_hardware()) {
            outputs_[i].cursor_dirty = true;
            outputs_[i].dirty = true;
        }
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

Compositor::SurfaceRecord *Compositor::surface_at(int32_t x, int32_t y, int32_t *out_lx,
                                                  int32_t *out_ly) const {
    SurfaceRecord *surf = nullptr;
    WindowHit hit = window_hit_at(x, y, &surf, out_lx, out_ly);
    return (hit == WindowHit::Content) ? surf : nullptr;
}

Compositor::SurfaceRecord *Compositor::topmost_mapped_surface(const SurfaceRecord *exclude) const {
    SurfaceRecord *surf = nullptr;
    wl_list_for_each_reverse(surf, &surfaces_, link) {
        if (surf != exclude && is_surface_visible(surf) && !is_popup_surface(surf) &&
            !is_layer_surface(surf)) {
            return surf;
        }
    }
    return nullptr;
}

uint32_t Compositor::mapped_surface_id_at(size_t z_index) const {
    size_t idx = 0;
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if (!surf->mapped || surf->is_cursor) {
            continue;
        }
        if (idx == z_index) {
            return surf->id;
        }
        idx++;
    }
    return 0;
}

uint32_t Compositor::pointer_focus_surface_id() const {
    return pointer_focus_ ? pointer_focus_->id : 0;
}

uint32_t Compositor::keyboard_focus_surface_id() const {
    return keyboard_focus_ ? keyboard_focus_->id : 0;
}

void Compositor::raise_surface(SurfaceRecord *surf) {
    if (!surf) {
        return;
    }
    if (surfaces_.prev != &surf->link) {
        wl_list_remove(&surf->link);
        wl_list_insert(surfaces_.prev, &surf->link);
        if (is_surface_visible(surf)) {
            add_damage_rect(window_frame_rect(surf));
        }
    }
    restack_child_popups_above(surf);
}

void Compositor::lower_surface(SurfaceRecord *surf) {
    if (!surf || surfaces_.next == &surf->link) {
        return;
    }
    wl_list_remove(&surf->link);
    wl_list_insert(&surfaces_, &surf->link);
    if (is_surface_visible(surf)) {
        add_damage_rect(window_frame_rect(surf));
    }
}

void Compositor::move_surface(SurfaceRecord *surf, int32_t x, int32_t y) {
    if (!surf) {
        return;
    }
    if (surf->placed && surf->x == x && surf->y == y) {
        return;
    }
    gfx::Rect old_rect = window_frame_rect(surf);
    surf->x = x;
    surf->y = y;
    surf->placed = true;
    if (is_surface_visible(surf)) {
        add_damage_rect(old_rect);
        add_damage_rect(window_frame_rect(surf));
        update_surface_outputs(surf);
    }
    sync_child_popups_on_parent_move(surf);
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

void Compositor::set_key_repeat(int32_t rate_cps, int32_t delay_ms) {
    repeat_rate_ = rate_cps > 0 ? rate_cps : 0;
    repeat_delay_ = delay_ms > 0 ? delay_ms : DEFAULT_REPEAT_DELAY;
    if (repeat_rate_ == 0) {
        cancel_key_repeat();
    }
    ResourceNode *node = nullptr;
    wl_list_for_each(node, &keyboard_resources_, link) {
        if (wl_resource_get_version(node->resource) >= WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION) {
            wl_keyboard_send_repeat_info(node->resource, repeat_rate_, repeat_delay_);
        }
    }
}

bool Compositor::set_keymap(const char *keymap_name) {
    if (!initialized_ || !keymap_name || !keymap_name[0]) {
        return false;
    }
    struct gfx_keymap next_km;
    gfx_keymap_init(&next_km);
    int rc = -1;
    if (strchr(keymap_name, '/')) {
        rc = gfx_keymap_load_file(&next_km, keymap_name);
    } else {
        rc = gfx_keymap_load_name(&next_km, keymap_name);
        if (rc < 0) {
            char local_path[192];
            snprintf(local_path, sizeof(local_path), "share/keymaps/%s.map", keymap_name);
            rc = gfx_keymap_load_file(&next_km, local_path);
        }
    }
    if (rc < 0) {
        return false;
    }

    next_km.modifiers = input_.keymap.modifiers;
    next_km.pending_dead = 0;
    input_.keymap = next_km;

    uint32_t size = 0;
    int fd = create_xkb_keymap_fd(&input_.keymap, &size);
    if (fd >= 0) {
        ResourceNode *node = nullptr;
        wl_list_for_each(node, &keyboard_resources_, link) {
            wl_keyboard_send_keymap(node->resource, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size);
        }
        close(fd);
    }
    if (verbose_) {
        printf("[OK] compositor: keymap=%s\n", input_.keymap.name);
        fflush(stdout);
    }
    return true;
}

Compositor::OutputSlot *Compositor::find_output_by_spec(const char *spec) {
    if (!spec || !spec[0] || strcmp(spec, "0") == 0) {
        return first_active_output();
    }
    char *end = nullptr;
    unsigned long id = strtoul(spec, &end, 10);
    if (end && *end == '\0' && id > 0) {
        return find_output_by_id(static_cast<uint32_t>(id));
    }
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active && strcmp(outputs_[i].name, spec) == 0) {
            return &outputs_[i];
        }
    }
    return nullptr;
}

void Compositor::init_ctl_socket() {
    if (!loop_ || !runtime_dir_[0]) {
        return;
    }
    int n = snprintf(ctl_sock_path_, sizeof(ctl_sock_path_), "%s/compositor-ctl.sock", runtime_dir_);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(ctl_sock_path_)) {
        ctl_sock_path_[0] = '\0';
        return;
    }

    struct sockaddr_un addr{};
    if (strlen(ctl_sock_path_) >= sizeof(addr.sun_path)) {
        ctl_sock_path_[0] = '\0';
        return;
    }

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return;
    }
    unlink(ctl_sock_path_);
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", ctl_sock_path_);

    if (bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0 ||
        listen(fd, 8) < 0) {
        close(fd);
        unlink(ctl_sock_path_);
        ctl_sock_path_[0] = '\0';
        return;
    }
    chmod(ctl_sock_path_, 0600);

    ctl_sock_fd_ = fd;
    ctl_sock_source_ = wl_event_loop_add_fd(loop_, ctl_sock_fd_, WL_EVENT_READABLE,
                                            &Compositor::on_ctl_readable, this);
    if (!ctl_sock_source_) {
        close(ctl_sock_fd_);
        ctl_sock_fd_ = -1;
        unlink(ctl_sock_path_);
        ctl_sock_path_[0] = '\0';
    }
}

void Compositor::destroy_ctl_socket() {
    if (ctl_sock_source_) {
        wl_event_source_remove(ctl_sock_source_);
        ctl_sock_source_ = nullptr;
    }
    if (ctl_sock_fd_ >= 0) {
        close(ctl_sock_fd_);
        ctl_sock_fd_ = -1;
    }
    if (ctl_sock_path_[0]) {
        unlink(ctl_sock_path_);
        ctl_sock_path_[0] = '\0';
    }
}

bool Compositor::handle_ctl_line(const char *line, char *resp, size_t resp_cap) {
    if (!line || !resp || resp_cap == 0) {
        return false;
    }
    char cmd[32] = {};
    char arg1[128] = {};
    char arg2[64] = {};
    char arg3[64] = {};
    int parts = sscanf(line, "%31s %127s %63s %63s", cmd, arg1, arg2, arg3);
    if (parts <= 0) {
        snprintf(resp, resp_cap, "ERR empty\n");
        return false;
    }

    if (strcmp(cmd, "GET_STATE") == 0) {
        snprintf(resp, resp_cap, "OK keymap=%s repeat=%d,%d outputs=%zu\n",
                 input_.keymap.name, repeat_rate_, repeat_delay_, output_count_);
        return true;
    }
    if (strcmp(cmd, "SET_OUTPUT_SCALE") == 0 && parts >= 3) {
        OutputSlot *slot = find_output_by_spec(arg1);
        long pct = strtol(arg2, nullptr, 10);
        if (!slot || pct < 100 || pct > 400) {
            snprintf(resp, resp_cap, "ERR invalid output or scale\n");
            return false;
        }
        uint32_t sc120 = static_cast<uint32_t>((pct * 120l + 50l) / 100l);
        if (sc120 < SCALE_100) sc120 = SCALE_100;
        if (sc120 > 480u) sc120 = 480u;
        bool ok = set_output_scale(slot->id, sc120);
        if (ok && display_) {
            wl_display_flush_clients(display_);
        }
        snprintf(resp, resp_cap, ok ? "OK scale=%ld\n" : "ERR scale_failed\n", pct);
        return ok;
    }
    if (strcmp(cmd, "SET_OUTPUT_POS") == 0 && parts >= 4) {
        OutputSlot *slot = find_output_by_spec(arg1);
        if (!slot) {
            snprintf(resp, resp_cap, "ERR output_not_found\n");
            return false;
        }
        int32_t ox = static_cast<int32_t>(strtol(arg2, nullptr, 10));
        int32_t oy = static_cast<int32_t>(strtol(arg3, nullptr, 10));
        bool ok = set_output_position(slot->id, ox, oy);
        if (ok && display_) {
            wl_display_flush_clients(display_);
        }
        snprintf(resp, resp_cap, ok ? "OK pos=%d,%d\n" : "ERR pos_failed\n", ox, oy);
        return ok;
    }
    if (strcmp(cmd, "SET_KEYMAP") == 0 && parts >= 2) {
        bool ok = set_keymap(arg1);
        if (ok && display_) {
            wl_display_flush_clients(display_);
        }
        snprintf(resp, resp_cap, ok ? "OK keymap=%s\n" : "ERR invalid_keymap\n",
                 input_.keymap.name);
        return ok;
    }
    if (strcmp(cmd, "SET_REPEAT") == 0 && parts >= 3) {
        int32_t rate = static_cast<int32_t>(strtol(arg1, nullptr, 10));
        int32_t delay = static_cast<int32_t>(strtol(arg2, nullptr, 10));
        if (rate < 0) rate = 0;
        if (rate > 200) rate = 200;
        if (delay < 50) delay = 50;
        if (delay > 5000) delay = 5000;
        set_key_repeat(rate, delay);
        if (display_) {
            wl_display_flush_clients(display_);
        }
        snprintf(resp, resp_cap, "OK repeat=%d,%d\n", repeat_rate_, repeat_delay_);
        return true;
    }

    snprintf(resp, resp_cap, "ERR unknown_command\n");
    return false;
}

int Compositor::on_ctl_readable(int fd, uint32_t mask, void *data) {
    (void)mask;
    auto *self = static_cast<Compositor *>(data);
    if (!self || fd < 0) {
        return 0;
    }
    while (true) {
        int cfd = accept(fd, nullptr, nullptr);
        if (cfd < 0) {
            break;
        }
        char req[256] = {};
        ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
        if (n > 0) {
            req[n] = '\0';
            char *nl = strpbrk(req, "\r\n");
            if (nl) *nl = '\0';
            char resp[256] = {};
            self->handle_ctl_line(req, resp, sizeof(resp));
            size_t rlen = strlen(resp);
            size_t off = 0;
            while (off < rlen) {
                ssize_t w = send(cfd, resp + off, rlen - off, MSG_NOSIGNAL);
                if (w <= 0) break;
                off += static_cast<size_t>(w);
            }
        }
        close(cfd);
    }
    return 0;
}

void Compositor::restore_default_cursor() {
    bool was_custom = cursor_client_controlled_ || cursor_surface_ != nullptr || !cursor_.visible();
    cursor_surface_ = nullptr;
    cursor_hot_x_ = 0;
    cursor_hot_y_ = 0;
    cursor_client_controlled_ = false;
    if (was_custom) {
        cursor_.set_shape(gfx::CursorShape::Arrow);
        cursor_.set_visible(true);
        sync_output_cursors(true);
    }
}

void Compositor::apply_cursor_surface() {
    if (!cursor_client_controlled_) {
        return;
    }
    if (!cursor_surface_ || !cursor_surface_->cursor_sprite ||
        !cursor_surface_->cursor_sprite->valid()) {
        if (cursor_.visible()) {
            cursor_.set_visible(false);
            sync_output_cursors(false);
        }
        return;
    }
    gfx::CursorSprite sp = *cursor_surface_->cursor_sprite;
    sp.hot_x = cursor_hot_x_;
    sp.hot_y = cursor_hot_y_;
    cursor_.set_sprite(sp);
    cursor_.set_visible(true);
    sync_output_cursors(true);
}

void Compositor::set_pointer_focus(SurfaceRecord *surf, int32_t lx, int32_t ly) {
    if (surf == pointer_focus_) {
        return;
    }

    if (pointer_focus_) {
        struct wl_client *old_client = wl_resource_get_client(pointer_focus_->resource);
        uint32_t leave_serial = wl_display_next_serial(display_);
        ResourceNode *node = nullptr;
        wl_list_for_each(node, &pointer_resources_, link) {
            if (wl_resource_get_client(node->resource) == old_client) {
                wl_pointer_send_leave(node->resource, leave_serial, pointer_focus_->resource);
                send_pointer_frame(node->resource);
            }
        }
        restore_default_cursor();
    }

    pointer_focus_ = surf;
    pointer_enter_serial_ = 0;

    if (pointer_focus_) {
        struct wl_client *new_client = wl_resource_get_client(pointer_focus_->resource);
        uint32_t enter_serial = wl_display_next_serial(display_);
        pointer_enter_serial_ = enter_serial;
        wl_fixed_t sx = wl_fixed_from_int(lx);
        wl_fixed_t sy = wl_fixed_from_int(ly);
        ResourceNode *node = nullptr;
        wl_list_for_each(node, &pointer_resources_, link) {
            if (wl_resource_get_client(node->resource) == new_client) {
                wl_pointer_send_enter(node->resource, enter_serial, pointer_focus_->resource, sx,
                                      sy);
                send_pointer_frame(node->resource);
            }
        }
    }
}

void Compositor::update_pointer_focus(int32_t x, int32_t y, uint32_t time_ms, bool send_motion) {
    if (!initialized_) {
        return;
    }

    /* Implicit pointer grab while any mouse button is held: keep focus on current surface. */
    if (pressed_button_count_ > 0 && pointer_focus_) {
        if (send_motion) {
            struct wl_client *client = wl_resource_get_client(pointer_focus_->resource);
            wl_fixed_t sx = wl_fixed_from_int(x - pointer_focus_->x);
            wl_fixed_t sy = wl_fixed_from_int(y - pointer_focus_->y);
            ResourceNode *node = nullptr;
            wl_list_for_each(node, &pointer_resources_, link) {
                if (wl_resource_get_client(node->resource) == client) {
                    wl_pointer_send_motion(node->resource, time_ms, sx, sy);
                    send_pointer_frame(node->resource);
                }
            }
        }
        return;
    }

    int32_t lx = 0;
    int32_t ly = 0;
    SurfaceRecord *hit_surf = nullptr;
    WindowHit hit = window_hit_at(x, y, &hit_surf, &lx, &ly);
    update_deco_hover(hit_surf, hit);

    SurfaceRecord *target = (hit == WindowHit::Content) ? hit_surf : nullptr;
    if (target != pointer_focus_) {
        set_pointer_focus(target, lx, ly);
        return;
    }

    if (send_motion && pointer_focus_) {
        struct wl_client *client = wl_resource_get_client(pointer_focus_->resource);
        wl_fixed_t sx = wl_fixed_from_int(lx);
        wl_fixed_t sy = wl_fixed_from_int(ly);
        ResourceNode *node = nullptr;
        wl_list_for_each(node, &pointer_resources_, link) {
            if (wl_resource_get_client(node->resource) == client) {
                wl_pointer_send_motion(node->resource, time_ms, sx, sy);
                send_pointer_frame(node->resource);
            }
        }
    }
}

void Compositor::send_keyboard_keymap(struct wl_resource *kbd_res) {
    uint32_t size = 0;
    int fd = create_xkb_keymap_fd(&input_.keymap, &size);
    if (fd < 0) {
        return;
    }
    wl_keyboard_send_keymap(kbd_res, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, size);
    close(fd);
}

void Compositor::send_keyboard_enter_to(struct wl_resource *kbd_res, SurfaceRecord *surf,
                                        uint32_t serial) {
    struct wl_array keys;
    wl_array_init(&keys);
    if (pressed_key_count_ > 0) {
        size_t bytes = pressed_key_count_ * sizeof(uint32_t);
        void *dst = wl_array_add(&keys, bytes);
        if (dst) {
            memcpy(dst, pressed_keys_, bytes);
        }
    }
    wl_keyboard_send_enter(kbd_res, serial, surf->resource, &keys);
    wl_array_release(&keys);
    wl_keyboard_send_modifiers(kbd_res, serial, mods_depressed_, 0, mods_locked_, 0);
}

void Compositor::send_keyboard_modifiers_to_focused(uint32_t serial) {
    if (!keyboard_focus_) {
        return;
    }
    struct wl_client *client = wl_resource_get_client(keyboard_focus_->resource);
    ResourceNode *node = nullptr;
    wl_list_for_each(node, &keyboard_resources_, link) {
        if (wl_resource_get_client(node->resource) == client) {
            wl_keyboard_send_modifiers(node->resource, serial, mods_depressed_, 0, mods_locked_, 0);
        }
    }
}

void Compositor::set_keyboard_focus(SurfaceRecord *surf) {
    if (surf == keyboard_focus_) {
        return;
    }

    cancel_key_repeat();

    SurfaceRecord *old_focus = keyboard_focus_;
    if (old_focus) {
        struct wl_client *old_client = wl_resource_get_client(old_focus->resource);
        uint32_t leave_serial = wl_display_next_serial(display_);
        ResourceNode *node = nullptr;
        wl_list_for_each(node, &keyboard_resources_, link) {
            if (wl_resource_get_client(node->resource) == old_client) {
                wl_keyboard_send_leave(node->resource, leave_serial, old_focus->resource);
            }
        }
    }

    keyboard_focus_ = surf;

    if (old_focus) {
        set_toplevel_activated(old_focus, false);
    }
    if (keyboard_focus_) {
        set_toplevel_activated(keyboard_focus_, true);
        struct wl_client *new_client = wl_resource_get_client(keyboard_focus_->resource);
        uint32_t enter_serial = wl_display_next_serial(display_);
        ResourceNode *node = nullptr;
        wl_list_for_each(node, &keyboard_resources_, link) {
            if (wl_resource_get_client(node->resource) == new_client) {
                send_keyboard_enter_to(node->resource, keyboard_focus_, enter_serial);
            }
        }
    }
}

bool Compositor::update_modifier_state(uint16_t keycode, int32_t value, bool *out_changed) {
    bool down = (value != 0);
    bool handled = true;
    switch (keycode) {
    case KEY_LEFTSHIFT:
        mod_lshift_ = down;
        break;
    case KEY_RIGHTSHIFT:
        mod_rshift_ = down;
        break;
    case KEY_LEFTCTRL:
        mod_lctrl_ = down;
        break;
    case KEY_RIGHTCTRL:
        mod_rctrl_ = down;
        break;
    case KEY_LEFTALT:
        mod_lalt_ = down;
        break;
    case KEY_RIGHTALT:
        mod_ralt_ = down;
        break;
    case KEY_LEFTMETA:
        mod_lsuper_ = down;
        break;
    case KEY_RIGHTMETA:
        mod_rsuper_ = down;
        break;
    case KEY_CAPSLOCK:
        if (value == 1) {
            mod_caps_ = !mod_caps_;
        }
        break;
    case KEY_NUMLOCK:
        if (value == 1) {
            mod_num_ = !mod_num_;
        }
        break;
    default:
        handled = false;
        break;
    }

    uint32_t new_dep = 0;
    if (mod_lshift_ || mod_rshift_) new_dep |= XKB_MOD_SHIFT;
    if (mod_lctrl_ || mod_rctrl_) new_dep |= XKB_MOD_CTRL;
    if (mod_lalt_) new_dep |= XKB_MOD_MOD1;
    if (mod_lsuper_ || mod_rsuper_) new_dep |= XKB_MOD_MOD4;
    if (mod_ralt_) new_dep |= XKB_MOD_MOD5;

    uint32_t new_lock = 0;
    if (mod_caps_) new_lock |= XKB_MOD_LOCK;
    if (mod_num_) new_lock |= XKB_MOD_MOD2;

    bool changed = (new_dep != mods_depressed_ || new_lock != mods_locked_);
    mods_depressed_ = new_dep;
    mods_locked_ = new_lock;
    if (out_changed) {
        *out_changed = changed;
    }
    return handled;
}

uint32_t Compositor::active_gfx_modifiers() const {
    uint32_t m = 0;
    if (mod_lshift_ || mod_rshift_) m |= GFX_MOD_SHIFT;
    if (mod_lctrl_ || mod_rctrl_) m |= GFX_MOD_CTRL;
    if (mod_lalt_) m |= GFX_MOD_ALT;
    if (mod_ralt_) m |= GFX_MOD_ALTGR;
    if (mod_lsuper_ || mod_rsuper_) m |= GFX_MOD_SUPER;
    if (mod_caps_) m |= GFX_MOD_CAPS;
    if (mod_num_) m |= GFX_MOD_NUM;
    return m;
}

void Compositor::arm_key_repeat(uint32_t keycode) {
    if (!key_repeat_timer_ || repeat_rate_ <= 0 || repeat_delay_ <= 0 || !keyboard_focus_) {
        cancel_key_repeat();
        return;
    }
    repeat_key_ = keycode;
    repeat_active_ = true;
    wl_event_source_timer_update(key_repeat_timer_, repeat_delay_);
}

void Compositor::cancel_key_repeat() {
    if (repeat_active_ && key_repeat_timer_) {
        wl_event_source_timer_update(key_repeat_timer_, 0);
    }
    repeat_active_ = false;
    repeat_key_ = 0;
}

void Compositor::clear_output_fd_sources() {
    for (size_t i = 0; i < drm_source_count_; i++) {
        if (drm_sources_[i].source) {
            wl_event_source_remove(drm_sources_[i].source);
            drm_sources_[i].source = nullptr;
        }
        drm_sources_[i].fd = -1;
    }
    drm_source_count_ = 0;

    for (size_t i = 0; i < hotplug_source_count_; i++) {
        if (hotplug_sources_[i].source) {
            wl_event_source_remove(hotplug_sources_[i].source);
            hotplug_sources_[i].source = nullptr;
        }
        hotplug_sources_[i].fd = -1;
    }
    hotplug_source_count_ = 0;
}

void Compositor::sync_output_fd_sources() {
    if (!loop_) {
        return;
    }
    clear_output_fd_sources();

    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (!outputs_[i].active) {
            continue;
        }
        int dfd = outputs_[i].backend.drm_fd();
        if (dfd >= 0) {
            bool exists = false;
            for (size_t j = 0; j < drm_source_count_; j++) {
                if (drm_sources_[j].fd == dfd) {
                    exists = true;
                    break;
                }
            }
            if (!exists && drm_source_count_ < MAX_OUTPUTS) {
                struct wl_event_source *src = wl_event_loop_add_fd(
                    loop_, dfd, WL_EVENT_READABLE, &Compositor::on_drm_readable, this);
                if (src) {
                    drm_sources_[drm_source_count_].fd = dfd;
                    drm_sources_[drm_source_count_].source = src;
                    drm_source_count_++;
                }
            }
        }

        int hfd = outputs_[i].backend.hotplug_fd();
        if (hfd >= 0) {
            bool exists = false;
            for (size_t j = 0; j < hotplug_source_count_; j++) {
                if (hotplug_sources_[j].fd == hfd) {
                    exists = true;
                    break;
                }
            }
            if (!exists && hotplug_source_count_ < MAX_OUTPUTS) {
                struct wl_event_source *src = wl_event_loop_add_fd(
                    loop_, hfd, WL_EVENT_READABLE, &Compositor::on_drm_hotplug, this);
                if (src) {
                    hotplug_sources_[hotplug_source_count_].fd = hfd;
                    hotplug_sources_[hotplug_source_count_].source = src;
                    hotplug_source_count_++;
                }
            }
        }
    }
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
    cancel_key_repeat();

    vt_session_.detach();

    clear_input_sources();
    clear_output_fd_sources();
    destroy_ctl_socket();
    if (input_hotplug_source_) {
        wl_event_source_remove(input_hotplug_source_);
        input_hotplug_source_ = nullptr;
    }
    if (sigint_source_) {
        wl_event_source_remove(sigint_source_);
        sigint_source_ = nullptr;
    }
    if (sigterm_source_) {
        wl_event_source_remove(sigterm_source_);
        sigterm_source_ = nullptr;
    }
    if (sigusr1_source_) {
        wl_event_source_remove(sigusr1_source_);
        sigusr1_source_ = nullptr;
    }
    if (sigusr2_source_) {
        wl_event_source_remove(sigusr2_source_);
        sigusr2_source_ = nullptr;
    }
    if (timer_source_) {
        wl_event_source_remove(timer_source_);
        timer_source_ = nullptr;
    }
    if (key_repeat_timer_) {
        wl_event_source_remove(key_repeat_timer_);
        key_repeat_timer_ = nullptr;
    }
    if (snap_hover_timer_) {
        wl_event_source_remove(snap_hover_timer_);
        snap_hover_timer_ = nullptr;
    }
    drag_snap_zone_ = SnapZone::None;
    drag_snap_preview_rect_ = gfx::Rect{0, 0, 0, 0};
    snap_hover_surface_id_ = 0;
    snap_hover_active_ = false;

    pointer_focus_ = nullptr;
    keyboard_focus_ = nullptr;
    pre_popup_keyboard_focus_ = nullptr;
    cursor_surface_ = nullptr;
    cursor_client_controlled_ = false;

    if (display_) {
        if (client_listener_added_) {
            wl_list_remove(&client_created_hook_.listener.link);
            client_listener_added_ = false;
        }
        wl_display_destroy_clients(display_);
        destroy_workspace_globals();
        destroy_session_lock_globals();
        destroy_shell_proto_globals();
        destroy_layer_shell_globals();
        destroy_xdg_globals();
        if (dmabuf_global_) {
            wl_global_destroy(dmabuf_global_);
            dmabuf_global_ = nullptr;
        }
        for (size_t i = 0; i < MAX_OUTPUTS; i++) {
            if (outputs_[i].global) {
                wl_global_destroy(outputs_[i].global);
                outputs_[i].global = nullptr;
            }
        }
        if (seat_global_) {
            wl_global_destroy(seat_global_);
            seat_global_ = nullptr;
        }
        if (compositor_global_) {
            wl_global_destroy(compositor_global_);
            compositor_global_ = nullptr;
        }
        wl_display_destroy(display_);
        display_ = nullptr;
        loop_ = nullptr;
    }

    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].cursor_attached && outputs_[i].backend.valid()) {
            outputs_[i].backend.detach_cursor(&outputs_[i].out_cursor);
        }
        outputs_[i].cursor_attached = false;
        outputs_[i].out_cursor.set_visible(false);
        outputs_[i].active = false;
        outputs_[i].id = 0;
        outputs_[i].backend = Output();
        outputs_[i].pending_damage.clear();
        outputs_[i].prev_damage.clear();
        outputs_[i].full_repaint_remaining = 0;
        outputs_[i].last_sw_cursor_rect = gfx::Rect{0, 0, 0, 0};
        outputs_[i].cursor_dirty = false;
        outputs_[i].dirty = false;
        outputs_[i].flip_pending = false;
        wl_list_init(&outputs_[i].clients);
        wl_list_init(&outputs_[i].xdg_outputs);
        wl_list_init(&outputs_[i].inflight_frame_callbacks);
    }
    output_count_ = 0;
    next_output_id_ = 1;

    if (input_initialized_) {
        gfx_input_close(&input_);
        input_initialized_ = false;
    }

    initialized_ = false;
    session_active_ = true;
    open_evdev_ = false;
    ptr_x_ = 0;
    ptr_y_ = 0;
    pointer_enter_serial_ = 0;
    last_button_serial_ = 0;
    last_key_serial_ = 0;
    cursor_hot_x_ = 0;
    cursor_hot_y_ = 0;
    pressed_button_count_ = 0;
    pressed_key_count_ = 0;
    mod_lshift_ = false;
    mod_rshift_ = false;
    mod_lctrl_ = false;
    mod_rctrl_ = false;
    mod_lalt_ = false;
    mod_ralt_ = false;
    mod_lsuper_ = false;
    mod_rsuper_ = false;
    mod_caps_ = false;
    mod_num_ = false;
    mods_depressed_ = 0;
    mods_locked_ = 0;
    repeat_key_ = 0;
    repeat_active_ = false;
    key_repeat_ticks_ = 0;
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
    wl_list_init(&seat_resources_);
    wl_list_init(&pointer_resources_);
    wl_list_init(&keyboard_resources_);
    wl_list_init(&surfaces_);
    wl_list_init(&layer_surfaces_);
    wl_list_init(&foreign_list_clients_);
    wl_list_init(&foreign_handles_);
    wl_list_init(&shell_clients_);
    wl_list_init(&lock_surfaces_);
    wl_list_init(&workspace_clients_);
    wl_list_init(&workspace_handles_);
    wl_list_init(&popup_grabs_);
    memset(workspaces_, 0, sizeof(workspaces_));
    workspace_count_ = 0;
    active_workspace_id_ = 0;
    next_workspace_id_ = 1u;
    active_lock_ = nullptr;
    session_locked_ = false;
    show_desktop_active_ = false;
    super_tap_pending_ = false;
    alt_tab_active_ = false;
    next_foreign_gen_ = 1;
    socket_name_[0] = '\0';
}

void Compositor::finish_output_frame(OutputSlot *slot) {
    if (!slot) {
        return;
    }
    uint32_t now_ms = monotonic_ms();
    struct wl_list to_fire;
    wl_list_init(&to_fire);
    wl_list_insert_list(&to_fire, &slot->inflight_frame_callbacks);
    wl_list_init(&slot->inflight_frame_callbacks);

    FrameCallbackNode *cb = nullptr;
    FrameCallbackNode *tmp = nullptr;
    wl_list_for_each_safe(cb, tmp, &to_fire, link) {
        struct wl_resource *res = cb->resource;
        wl_callback_send_done(res, now_ms);
        wl_resource_destroy(res);
    }

    if (verbose_ && slot->active) {
        OutputInfo after = slot->backend.info();
        printf("[FRAME] flips=%llu pos=%d,%d clients=%zu surfaces=%zu dmg=%llu out=%s\n",
               static_cast<unsigned long long>(after.flip_count), ptr_x_, ptr_y_, active_clients_,
               mapped_surfaces_, static_cast<unsigned long long>(last_frame_damaged_pixels_),
               slot->name);
        fflush(stdout);
    }
}

bool Compositor::render_output(OutputSlot *slot) {
    if (!initialized_ || !session_active_ || !slot || !slot->active || slot->flip_pending) {
        return false;
    }

    gfx::Rect phys_full{0, 0, slot->phys_width, slot->phys_height};
    if (phys_full.empty()) {
        return false;
    }

    /* Fold coalesced software cursor movement on this output into physical damage once per frame. */
    if (slot->cursor_dirty) {
        gfx::Rect cur = output_cursor_local_rect(slot);
        if (!slot->last_sw_cursor_rect.empty()) {
            slot->pending_damage.add(slot->last_sw_cursor_rect.intersect(phys_full));
        }
        if (!cur.empty()) {
            slot->pending_damage.add(cur.intersect(phys_full));
        }
        slot->last_sw_cursor_rect = cur;
        slot->cursor_dirty = false;
    }

    Region scene_damage = slot->pending_damage;
    scene_damage.intersect_rect(phys_full);

    /* Begin frame before querying EGL_BUFFER_AGE_EXT so the output's EGLSurface is current. */
    if (!slot->backend.begin_frame()) {
        return false;
    }

    /* Double-buffered swapchain (buffer age = 2): back buffer needs prev_damage U scene_damage. */
    Region repaint;
    if (slot->full_repaint_remaining > 0 || slot->backend.needs_full_repaint()) {
        repaint.add(phys_full);
    } else {
        repaint = scene_damage;
        repaint.union_with(slot->prev_damage);
        repaint.intersect_rect(phys_full);
    }

    uint64_t backdrop_px = 0;
    uint64_t drawn_surfaces = 0;
    const int32_t ox = slot->x;
    const int32_t oy = slot->y;
    const uint32_t sc120 = slot->scale_120;
    int32_t border_px = logical_to_phys_coord(SSD_BORDER_WIDTH, sc120);
    if (border_px < 1) {
        border_px = 1;
    }

    if (!repaint.empty()) {
        SurfaceRecord *surf = nullptr;
        wl_list_for_each(surf, &surfaces_, link) {
            if (is_surface_visible(surf) && has_ssd(surf)) {
                ensure_titlebar_texture(surf, sc120);
            }
        }

        /* Top-to-bottom visibility pass in output-physical coordinates across stacking bands. */
        Region visible = repaint;
        wl_list_for_each(surf, &surfaces_, link) {
            surf->render_clip.clear();
        }
        for (int band = 5; band >= 0; band--) {
            wl_list_for_each_reverse(surf, &surfaces_, link) {
                if (!is_surface_visible(surf) || visible.empty() ||
                    surface_stack_band(surf) != band) {
                    continue;
                }
                bool ssd = has_ssd(surf);
                gfx::Rect local_srect{surf->x - ox, surf->y - oy, surf->width, surf->height};
                gfx::Rect phys_srect = logical_to_phys_rect(local_srect, sc120);
                if (phys_srect.empty()) {
                    continue;
                }
                gfx::Rect phys_tbrect{0, 0, 0, 0};
                gfx::Rect phys_frect = phys_srect;
                if (ssd) {
                    gfx::Rect local_tb{surf->x - ox, surf->y - oy - SSD_TITLEBAR_HEIGHT,
                                       surf->width, SSD_TITLEBAR_HEIGHT};
                    phys_tbrect = logical_to_phys_rect(local_tb, sc120);
                    phys_frect = gfx::Rect{
                        phys_srect.x - border_px,
                        phys_tbrect.y - border_px,
                        phys_srect.w + border_px * 2,
                        phys_tbrect.h + phys_srect.h + border_px * 2,
                    };
                }
                surf->render_clip = visible;
                surf->render_clip.intersect_rect(phys_frect);
                if (surf->render_clip.empty()) {
                    continue;
                }
                if (surf->format == BufferFormat::Xrgb8888) {
                    visible.subtract(phys_srect, true);
                } else if (!surf->opaque_region.empty()) {
                    Region op = surf->opaque_region;
                    op.intersect_rect(gfx::Rect{0, 0, surf->width, surf->height});
                    for (size_t oi = 0; oi < op.count(); oi++) {
                        const gfx::Rect &r = op.rects()[oi];
                        gfx::Rect local_op{local_srect.x + r.x, local_srect.y + r.y, r.w, r.h};
                        visible.subtract(logical_opaque_to_phys(local_op, sc120), true);
                    }
                }
                if (ssd && !phys_tbrect.empty()) {
                    visible.subtract(phys_tbrect, true);
                }
            }
        }

        /* Paint only visible (unoccluded) damaged backdrop regions. */
        gfx::Color backdrop = session_locked_ ? gfx::Color::rgb(14, 18, 28) : BACKDROP_COLOR;
        backdrop_px = visible.area();
        for (size_t i = 0; i < visible.count(); i++) {
            slot->backend.fill_rect(visible.rects()[i], backdrop);
        }

        /* Composite visible surface slices and SSD frames bottom-to-top across stacking bands. */
        for (int band = 0; band <= 5; band++) {
            wl_list_for_each(surf, &surfaces_, link) {
                if (!is_surface_visible(surf) || surf->render_clip.empty() ||
                    surface_stack_band(surf) != band) {
                    continue;
                }
                drawn_surfaces++;
                bool ssd = has_ssd(surf);
                XdgToplevelRecord *tl = ssd ? surf->xdg_surface->toplevel : nullptr;
                gfx::Rect local_srect{surf->x - ox, surf->y - oy, surf->width, surf->height};
                gfx::Rect phys_srect = logical_to_phys_rect(local_srect, sc120);
                gfx::Rect phys_tbrect{0, 0, 0, 0};
                if (ssd) {
                    gfx::Rect local_tb{surf->x - ox, surf->y - oy - SSD_TITLEBAR_HEIGHT,
                                       surf->width, SSD_TITLEBAR_HEIGHT};
                    phys_tbrect = logical_to_phys_rect(local_tb, sc120);
                }
                for (size_t i = 0; i < surf->render_clip.count(); i++) {
                    const gfx::Rect &clip = surf->render_clip.rects()[i];
                    if (ssd && tl) {
                        if (tl->titlebar_tex && !phys_tbrect.empty()) {
                            gfx::Rect tb_src{0, 0, tl->titlebar_phys_w, tl->titlebar_phys_h};
                            slot->backend.blit_texture_scaled(tl->titlebar_tex, tb_src, phys_tbrect,
                                                              &clip);
                        }
                        DecorationRenderer::draw_border(slot->backend, phys_srect.x, phys_srect.y,
                                                        phys_srect.w, phys_srect.h, tl->activated,
                                                        clip, border_px, phys_tbrect.h);
                    }
                    slot->backend.blit_texture_scaled(surf->texture, surf->src_rect, phys_srect,
                                                      &clip);
                }
            }
        }

        /* Draw translucent Fluent snap-zone preview during edge/corner window drag (10.6). */
        if (!drag_snap_preview_rect_.empty()) {
            gfx::Rect local_pr{drag_snap_preview_rect_.x - ox, drag_snap_preview_rect_.y - oy,
                               drag_snap_preview_rect_.w, drag_snap_preview_rect_.h};
            gfx::Rect phys_pr = logical_to_phys_rect(local_pr, sc120);
            int32_t bw = border_px * 2;
            if (bw < 2) bw = 2;
            gfx::Color fill_col = gfx::Color::rgba(0, 120, 212, 56);
            gfx::Color edge_col = gfx::Color::rgba(0, 120, 212, 220);
            for (size_t i = 0; i < repaint.count(); i++) {
                gfx::Rect clip = repaint.rects()[i].intersect(phys_pr);
                if (clip.empty()) {
                    continue;
                }
                slot->backend.fill_rect(clip, fill_col);
                gfx::Rect top{phys_pr.x, phys_pr.y, phys_pr.w, bw};
                gfx::Rect bot{phys_pr.x, phys_pr.y + phys_pr.h - bw, phys_pr.w, bw};
                gfx::Rect lft{phys_pr.x, phys_pr.y, bw, phys_pr.h};
                gfx::Rect rgt{phys_pr.x + phys_pr.w - bw, phys_pr.y, bw, phys_pr.h};
                gfx::Rect c;
                c = top.intersect(clip); if (!c.empty()) slot->backend.fill_rect(c, edge_col);
                c = bot.intersect(clip); if (!c.empty()) slot->backend.fill_rect(c, edge_col);
                c = lft.intersect(clip); if (!c.empty()) slot->backend.fill_rect(c, edge_col);
                c = rgt.intersect(clip); if (!c.empty()) slot->backend.fill_rect(c, edge_col);
            }
        }

        /* Draw software cursor clipped strictly to repainted rects to avoid shadow double-blending. */
        if (!slot->out_cursor.using_hardware() && slot->out_cursor.visible()) {
            gfx::Rect crect = output_cursor_local_rect(slot);
            if (!crect.empty()) {
                for (size_t i = 0; i < repaint.count(); i++) {
                    gfx::Rect cclip = repaint.rects()[i].intersect(crect);
                    if (!cclip.empty()) {
                        slot->backend.draw_cursor(slot->out_cursor, &cclip);
                    }
                }
            }
        }
    }

    /* Snapshot callbacks for surfaces whose primary output is this slot. */
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if (!wl_list_empty(&surf->committed_frame_callbacks) && output_for_surface(surf) == slot) {
            wl_list_insert_list(slot->inflight_frame_callbacks.prev,
                                &surf->committed_frame_callbacks);
            wl_list_init(&surf->committed_frame_callbacks);
        }
    }

    bool pending = false;
    if (!slot->backend.present(repaint.rects(), repaint.count(), &pending)) {
        printf("[ERR] compositor: output %s present failed: %s\n", slot->name, strerror(errno));
        return false;
    }

    if (slot->full_repaint_remaining > 0) {
        slot->full_repaint_remaining--;
    }
    slot->prev_damage = scene_damage;
    slot->pending_damage.clear();

    uint64_t dmg_px = repaint.area();
    total_frames_rendered_++;
    last_frame_damaged_pixels_ = dmg_px;
    total_damaged_pixels_ += dmg_px;
    last_frame_backdrop_pixels_ = backdrop_px;
    last_frame_drawn_surfaces_ = drawn_surfaces;

    slot->dirty = false;
    slot->flip_pending = pending;

    if (!slot->flip_pending) {
        finish_output_frame(slot);
    }
    return true;
}

void Compositor::render_dirty_outputs() {
    if (!session_active_) {
        return;
    }
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active && outputs_[i].dirty && !outputs_[i].flip_pending) {
            render_output(&outputs_[i]);
        }
    }
}

bool Compositor::attach_vt(int vt_fd) {
    if (!initialized_ || !loop_) {
        return false;
    }
    if (!sigusr1_source_) {
        sigusr1_source_ = wl_event_loop_add_signal(loop_, SIGUSR1, &Compositor::on_vt_release,
                                                   this);
    }
    if (!sigusr2_source_) {
        sigusr2_source_ = wl_event_loop_add_signal(loop_, SIGUSR2, &Compositor::on_vt_acquire,
                                                   this);
    }
    if (!sigusr1_source_ || !sigusr2_source_) {
        if (sigusr1_source_) {
            wl_event_source_remove(sigusr1_source_);
            sigusr1_source_ = nullptr;
        }
        if (sigusr2_source_) {
            wl_event_source_remove(sigusr2_source_);
            sigusr2_source_ = nullptr;
        }
        return false;
    }

    bool initially_active = true;
    if (!vt_session_.attach(vt_fd, &initially_active)) {
        wl_event_source_remove(sigusr1_source_);
        sigusr1_source_ = nullptr;
        wl_event_source_remove(sigusr2_source_);
        sigusr2_source_ = nullptr;
        return false;
    }
    if (!initially_active) {
        suspend_session();
    }
    return true;
}

void Compositor::suspend_session() {
    if (!initialized_ || !session_active_) {
        return;
    }
    session_active_ = false;
    cancel_key_repeat();
    cancel_window_grab();
    dismiss_all_grabbed_popups();

    /* Clear held keys/modifiers so VT-switch chord keys never stick upon return. */
    pressed_button_count_ = 0;
    pressed_key_count_ = 0;
    mod_lshift_ = false;
    mod_rshift_ = false;
    mod_lctrl_ = false;
    mod_rctrl_ = false;
    mod_lalt_ = false;
    mod_ralt_ = false;
    mod_lsuper_ = false;
    mod_rsuper_ = false;
    mods_depressed_ = 0;
    set_pointer_focus(nullptr, 0, 0);
    set_keyboard_focus(nullptr);

    clear_input_sources();
    if (input_hotplug_source_) {
        wl_event_source_remove(input_hotplug_source_);
        input_hotplug_source_ = nullptr;
    }
    if (open_evdev_ && input_initialized_) {
        gfx_input_close(&input_);
    }

    clear_output_fd_sources();

    /* Suspend secondary outputs before primary so CRTC restore runs before DROP_MASTER. */
    for (size_t i = MAX_OUTPUTS; i > 0; i--) {
        OutputSlot *slot = &outputs_[i - 1];
        if (!slot->active) {
            continue;
        }
        slot->out_cursor.set_visible(false);
        slot->flip_pending = false;
        slot->backend.suspend();
    }
}

void Compositor::resume_session() {
    if (!initialized_ || session_active_) {
        return;
    }

    /* Resume primary output first so SET_MASTER runs before secondary CRTC restores. */
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        OutputSlot *slot = &outputs_[i];
        if (!slot->active) {
            continue;
        }
        slot->backend.resume();
        slot->flip_pending = false;
    }

    sync_output_fd_sources();

    if (open_evdev_ && input_initialized_) {
        gfx_input_reopen(&input_);
        if (input_.hotplug_fd >= 0) {
            input_hotplug_source_ = wl_event_loop_add_fd(loop_, input_.hotplug_fd,
                                                         WL_EVENT_READABLE,
                                                         &Compositor::on_input_readable, this);
        }
        sync_input_sources();
    }

    session_active_ = true;
    sync_output_cursors(true);
    damage_all();
    set_keyboard_focus(topmost_mapped_surface());
    update_pointer_focus(ptr_x_, ptr_y_, monotonic_ms(), false);
}

int Compositor::step(int timeout_ms) {
    if (!initialized_) {
        return -1;
    }
    render_dirty_outputs();
    wl_display_flush_clients(display_);

    int rc = wl_event_loop_dispatch(loop_, timeout_ms);
    if (rc < 0 && errno != EINTR) {
        printf("[ERR] compositor: wl_event_loop_dispatch failed: %s\n", strerror(errno));
        exit_rc_ = 1;
        running_ = false;
        return -1;
    }

    if (running_) {
        render_dirty_outputs();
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
    if (!session_active_) {
        return;
    }
    uint32_t time_ms = ev.time_us != 0 ? static_cast<uint32_t>(ev.time_us / 1000ull)
                                       : monotonic_ms();

    switch (ev.type) {
    case GFX_INPUT_POINTER_MOTION: {
        int32_t ox = ptr_x_;
        int32_t oy = ptr_y_;
        int64_t nx = static_cast<int64_t>(ox) + static_cast<int64_t>(ev.dx);
        int64_t ny = static_cast<int64_t>(oy) + static_cast<int64_t>(ev.dy);
        if (nx < INT32_MIN) nx = INT32_MIN;
        if (nx > INT32_MAX) nx = INT32_MAX;
        if (ny < INT32_MIN) ny = INT32_MIN;
        if (ny > INT32_MAX) ny = INT32_MAX;
        set_pointer_position(static_cast<int32_t>(nx), static_cast<int32_t>(ny));
        if (ptr_x_ != ox || ptr_y_ != oy) {
            if (!handle_grab_motion(ptr_x_, ptr_y_)) {
                update_pointer_focus(ptr_x_, ptr_y_, time_ms, true);
            }
        }
        break;
    }
    case GFX_INPUT_POINTER_ABS: {
        int32_t ox = ptr_x_;
        int32_t oy = ptr_y_;
        gfx::Rect bb = desktop_bounds();
        set_pointer_position(bb.x + ev.x, bb.y + ev.y);
        if (ptr_x_ != ox || ptr_y_ != oy) {
            if (!handle_grab_motion(ptr_x_, ptr_y_)) {
                update_pointer_focus(ptr_x_, ptr_y_, time_ms, true);
            }
        }
        break;
    }
    case GFX_INPUT_POINTER_BUTTON: {
        if (ev.value == 1) {
            super_tap_pending_ = false;
            bool already = false;
            for (size_t i = 0; i < pressed_button_count_; i++) {
                if (pressed_buttons_[i] == ev.code) {
                    already = true;
                    break;
                }
            }
            if (!already && pressed_button_count_ < MAX_PRESSED_BUTTONS) {
                pressed_buttons_[pressed_button_count_++] = ev.code;
            }

            uint32_t serial = wl_display_next_serial(display_);
            last_button_serial_ = serial;

            /* Window management click-to-focus, SSD chrome controls, and Alt+drag grabs. */
            if (pressed_button_count_ == 1) {
                if (handle_wm_button_press(ev.code, time_ms)) {
                    break;
                }
                update_pointer_focus(ptr_x_, ptr_y_, time_ms, false);
            }
            if (pointer_focus_) {
                struct wl_client *client = wl_resource_get_client(pointer_focus_->resource);
                ResourceNode *node = nullptr;
                wl_list_for_each(node, &pointer_resources_, link) {
                    if (wl_resource_get_client(node->resource) == client) {
                        wl_pointer_send_button(node->resource, serial, time_ms, ev.code,
                                               WL_POINTER_BUTTON_STATE_PRESSED);
                        send_pointer_frame(node->resource);
                    }
                }
            }
        } else if (ev.value == 0) {
            for (size_t i = 0; i < pressed_button_count_; i++) {
                if (pressed_buttons_[i] == ev.code) {
                    pressed_buttons_[i] = pressed_buttons_[--pressed_button_count_];
                    break;
                }
            }
            if (handle_wm_button_release(ev.code, time_ms)) {
                break;
            }
            if (pointer_focus_) {
                struct wl_client *client = wl_resource_get_client(pointer_focus_->resource);
                uint32_t serial = wl_display_next_serial(display_);
                ResourceNode *node = nullptr;
                wl_list_for_each(node, &pointer_resources_, link) {
                    if (wl_resource_get_client(node->resource) == client) {
                        wl_pointer_send_button(node->resource, serial, time_ms, ev.code,
                                               WL_POINTER_BUTTON_STATE_RELEASED);
                        send_pointer_frame(node->resource);
                    }
                }
            }
            if (pressed_button_count_ == 0) {
                update_pointer_focus(ptr_x_, ptr_y_, time_ms, false);
            }
        }
        break;
    }
    case GFX_INPUT_POINTER_SCROLL: {
        if (!pointer_focus_) {
            break;
        }
        struct wl_client *client = wl_resource_get_client(pointer_focus_->resource);
        ResourceNode *node = nullptr;
        wl_list_for_each(node, &pointer_resources_, link) {
            if (wl_resource_get_client(node->resource) != client) {
                continue;
            }
            int ver = wl_resource_get_version(node->resource);
            if (ver >= WL_POINTER_AXIS_SOURCE_SINCE_VERSION) {
                wl_pointer_send_axis_source(node->resource, WL_POINTER_AXIS_SOURCE_WHEEL);
            }
            if (ev.dy != 0) {
                /* Linux REL_WHEEL positive = up; Wayland vertical axis negative = up. */
                int32_t discrete = -ev.dy;
                wl_fixed_t val = wl_fixed_from_int(discrete * 15);
                if (ver >= WL_POINTER_AXIS_DISCRETE_SINCE_VERSION) {
                    wl_pointer_send_axis_discrete(node->resource,
                                                  WL_POINTER_AXIS_VERTICAL_SCROLL, discrete);
                }
                wl_pointer_send_axis(node->resource, time_ms, WL_POINTER_AXIS_VERTICAL_SCROLL, val);
            }
            if (ev.dx != 0) {
                wl_fixed_t val = wl_fixed_from_int(ev.dx * 15);
                if (ver >= WL_POINTER_AXIS_DISCRETE_SINCE_VERSION) {
                    wl_pointer_send_axis_discrete(node->resource,
                                                  WL_POINTER_AXIS_HORIZONTAL_SCROLL, ev.dx);
                }
                wl_pointer_send_axis(node->resource, time_ms, WL_POINTER_AXIS_HORIZONTAL_SCROLL,
                                     val);
            }
            send_pointer_frame(node->resource);
        }
        break;
    }
    case GFX_INPUT_KEY: {
        /* Per Wayland protocol, wl_keyboard.key only emits pressed/released, never evdev repeat. */
        if (ev.value == 2) {
            break;
        }

        uint32_t eff_mods = active_gfx_modifiers() | ev.modifiers;
        bool is_super_key = (ev.code == KEY_LEFTMETA || ev.code == KEY_RIGHTMETA);
        if (!session_locked_ && ev.value == 1) {
            if (is_super_key && pressed_key_count_ == 0 && pressed_button_count_ == 0 &&
                (eff_mods & ~(GFX_MOD_SUPER | GFX_MOD_CAPS | GFX_MOD_NUM)) == 0) {
                super_tap_pending_ = true;
            } else if (!is_super_key) {
                super_tap_pending_ = false;
            }
        }
        if (ev.value == 1 && ev.code == KEY_BACKSPACE &&
            (eff_mods & (GFX_MOD_CTRL | GFX_MOD_ALT)) == (GFX_MOD_CTRL | GFX_MOD_ALT)) {
            stop();
            break;
        }
        if (ev.value == 1) {
            int target_vt = vt_target_for_shortcut(ev.code, eff_mods);
            if (target_vt > 0 && vt_session_.active()) {
                vt_session_.switch_to(target_vt);
                break;
            }
        }
        if (!session_locked_ && ev.value == 1 && handle_popup_key_press(ev.code)) {
            break;
        }
        if (!session_locked_ && ev.value == 1 && handle_wm_shortcut(ev.code, eff_mods)) {
            break;
        }

        bool is_press = (ev.value == 1);
        if (is_press) {
            bool already = false;
            for (size_t i = 0; i < pressed_key_count_; i++) {
                if (pressed_keys_[i] == ev.code) {
                    already = true;
                    break;
                }
            }
            if (already) {
                break;
            }
            if (pressed_key_count_ < MAX_PRESSED_KEYS) {
                pressed_keys_[pressed_key_count_++] = ev.code;
            }
        } else {
            bool found = false;
            for (size_t i = 0; i < pressed_key_count_; i++) {
                if (pressed_keys_[i] == ev.code) {
                    pressed_keys_[i] = pressed_keys_[--pressed_key_count_];
                    found = true;
                    break;
                }
            }
            if (!found && !is_modifier_keycode(ev.code)) {
                break;
            }
        }

        bool mods_changed = false;
        update_modifier_state(ev.code, ev.value, &mods_changed);

        if (!is_press && is_super_key && super_tap_pending_) {
            super_tap_pending_ = false;
            if (has_shell_client()) {
                broadcast_shell_hotkey(ZBRISA_SHELL_V1_HOTKEY_ACTION_START,
                                       active_gfx_modifiers());
            }
        }
        if (!is_press && alt_tab_active_ &&
            (ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) && !mod_lalt_ && !mod_ralt_) {
            alt_tab_active_ = false;
            if (has_shell_client()) {
                broadcast_shell_hotkey(ZBRISA_SHELL_V1_HOTKEY_ACTION_ALT_TAB_COMMIT,
                                       active_gfx_modifiers());
            }
        }

        if (is_press && !is_modifier_keycode(ev.code)) {
            arm_key_repeat(ev.code);
        } else if (!is_press && repeat_active_ && ev.code == repeat_key_) {
            cancel_key_repeat();
        }

        if (keyboard_focus_) {
            struct wl_client *client = wl_resource_get_client(keyboard_focus_->resource);
            uint32_t serial = wl_display_next_serial(display_);
            if (is_press) {
                last_key_serial_ = serial;
            }
            uint32_t state =
                is_press ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
            ResourceNode *node = nullptr;
            wl_list_for_each(node, &keyboard_resources_, link) {
                if (wl_resource_get_client(node->resource) == client) {
                    wl_keyboard_send_key(node->resource, serial, time_ms, ev.code, state);
                }
            }
            if (mods_changed) {
                send_keyboard_modifiers_to_focused(wl_display_next_serial(display_));
            }
        }
        break;
    }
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

void Compositor::send_output_info(OutputSlot *slot, struct wl_resource *resource, bool initial) {
    if (!slot || !slot->active || !resource) {
        return;
    }
    uint32_t version = static_cast<uint32_t>(wl_resource_get_version(resource));
    int32_t refresh_mhz = static_cast<int32_t>(slot->refresh_hz * 1000u);
    int32_t int_scale = static_cast<int32_t>((slot->scale_120 + 119u) / 120u);
    if (int_scale < 1) {
        int_scale = 1;
    }

    wl_output_send_geometry(resource, slot->x, slot->y, static_cast<int32_t>(slot->mm_width),
                            static_cast<int32_t>(slot->mm_height), WL_OUTPUT_SUBPIXEL_UNKNOWN,
                            "BrisaOS", slot->name, WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(resource, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                        slot->phys_width, slot->phys_height, refresh_mhz);
    if (version >= WL_OUTPUT_SCALE_SINCE_VERSION) {
        wl_output_send_scale(resource, int_scale);
    }
    if (initial && version >= WL_OUTPUT_NAME_SINCE_VERSION) {
        wl_output_send_name(resource, slot->name);
    }
    if (initial && version >= WL_OUTPUT_DESCRIPTION_SINCE_VERSION) {
        wl_output_send_description(resource, "BrisaOS Display Output");
    }
    if (version >= WL_OUTPUT_DONE_SINCE_VERSION) {
        wl_output_send_done(resource);
    }
}

void Compositor::notify_output_changed(uint32_t output_id) {
    if (!initialized_) {
        return;
    }
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        OutputSlot *slot = &outputs_[i];
        if (!slot->active) {
            continue;
        }
        if (output_id != 0 && slot->id != output_id) {
            continue;
        }
        OutputInfo info = slot->backend.info();
        if (info.width > 0 && info.height > 0) {
            slot->phys_width = info.width;
            slot->phys_height = info.height;
            slot->width = phys_to_logical_dim(info.width, slot->scale_120);
            slot->height = phys_to_logical_dim(info.height, slot->scale_120);
            slot->work_area = gfx::Rect{slot->x, slot->y, slot->width, slot->height};
        }
        if (info.refresh_hz > 0) {
            slot->refresh_hz = info.refresh_hz;
        }
        slot->mm_width = info.mm_width;
        slot->mm_height = info.mm_height;
        if (info.name[0]) {
            snprintf(slot->name, sizeof(slot->name), "%s", info.name);
        }
        slot->out_cursor.set_bounds(slot->phys_width, slot->phys_height);
        slot->flip_pending = false;
        slot->last_sw_cursor_rect = output_cursor_local_rect(slot);
        slot->cursor_dirty = false;
        damage_output(slot);

        OutputResourceNode *node = nullptr;
        wl_list_for_each(node, &slot->clients, link) {
            send_output_info(slot, node->resource, false);
        }
        broadcast_xdg_output_info(slot);
    }

    update_desktop_bounds();
    set_pointer_position(ptr_x_, ptr_y_);
    arrange_all_layer_surfaces();
    update_all_surface_outputs();
}

CompositorStats Compositor::stats() const {
    CompositorStats s{};
    s.active_clients = active_clients_;
    s.total_clients = total_clients_;
    s.active_surfaces = active_surfaces_;
    s.mapped_surfaces = mapped_surfaces_;
    s.active_regions = active_regions_;
    s.committed_buffers = committed_buffers_;
    uint64_t flips = 0;
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active) {
            flips += outputs_[i].backend.info().flip_count;
        }
    }
    s.flip_count = flips;
    s.total_frames_rendered = total_frames_rendered_;
    s.total_damaged_pixels = total_damaged_pixels_;
    s.last_frame_damaged_pixels = last_frame_damaged_pixels_;
    s.last_frame_backdrop_pixels = last_frame_backdrop_pixels_;
    s.last_frame_drawn_surfaces = last_frame_drawn_surfaces_;
    s.key_repeat_ticks = key_repeat_ticks_;
    return s;
}

int Compositor::on_drm_readable(int fd, uint32_t mask, void *data) {
    (void)mask;
    auto *self = static_cast<Compositor *>(data);
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        OutputSlot *slot = &self->outputs_[i];
        if (!slot->active || slot->backend.drm_fd() != fd) {
            continue;
        }
        if (slot->backend.handle_page_flip()) {
            slot->flip_pending = false;
            self->finish_output_frame(slot);
        }
    }
    return 0;
}

int Compositor::on_drm_hotplug(int fd, uint32_t mask, void *data) {
    (void)mask;
    auto *self = static_cast<Compositor *>(data);
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        OutputSlot *slot = &self->outputs_[i];
        if (!slot->active || slot->backend.hotplug_fd() != fd) {
            continue;
        }
        if (slot->backend.handle_hotplug()) {
            self->notify_output_changed(slot->id);
        }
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

int Compositor::on_vt_release(int sig, void *data) {
    (void)sig;
    auto *self = static_cast<Compositor *>(data);
    self->suspend_session();
    self->vt_session_.ack_release();
    return 0;
}

int Compositor::on_vt_acquire(int sig, void *data) {
    (void)sig;
    auto *self = static_cast<Compositor *>(data);
    self->vt_session_.ack_acquire();
    self->resume_session();
    return 0;
}

int Compositor::on_timer(void *data) {
    auto *self = static_cast<Compositor *>(data);
    self->stop();
    return 0;
}

int Compositor::on_key_repeat_timer(void *data) {
    auto *self = static_cast<Compositor *>(data);
    if (!self->repeat_active_ || !self->keyboard_focus_ || self->repeat_rate_ <= 0) {
        self->cancel_key_repeat();
        return 0;
    }
    self->key_repeat_ticks_++;
    int32_t interval_ms = 1000 / self->repeat_rate_;
    if (interval_ms < 1) {
        interval_ms = 1;
    }
    wl_event_source_timer_update(self->key_repeat_timer_, interval_ms);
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
    OutputSlot *target = output_at_point(ptr_x_, ptr_y_);
    if (!target) {
        target = first_active_output();
    }
    int32_t ox = target ? target->x : 0;
    int32_t oy = target ? target->y : 0;
    int32_t ow = target ? target->width : 640;
    int32_t oh = target ? target->height : 480;

    if (mapped_surfaces_ == 0) {
        next_surface_slot_ = 0;
    }
    int32_t slot = next_surface_slot_++;
    int32_t max_off_x = ow > 192 ? (ow - 192) : 1;
    int32_t max_off_y = oh > 192 ? (oh - 192) : 1;
    int32_t off_x = (slot * 48) % max_off_x;
    int32_t off_y = (slot * 36) % max_off_y;
    int32_t base_x = ow > 128 ? 64 : 0;
    int32_t base_y = oh > 128 ? 64 : 0;
    surf->x = ox + base_x + off_x;
    surf->y = oy + base_y + off_y;
    surf->placed = true;
}

void Compositor::detach_pending_buffer(SurfaceRecord *surf) {
    if (surf && surf->pending_buffer) {
        wl_list_remove(&surf->pending_buffer_destroy.link);
        wl_list_init(&surf->pending_buffer_destroy.link);
        surf->pending_buffer = nullptr;
    }
}

void Compositor::release_held_dmabuf_buffer(SurfaceRecord *surf, bool send_release) {
    if (!surf || !surf->held_dmabuf_buffer) {
        return;
    }
    struct wl_resource *buf = surf->held_dmabuf_buffer;
    wl_list_remove(&surf->held_dmabuf_destroy.link);
    wl_list_init(&surf->held_dmabuf_destroy.link);
    surf->held_dmabuf_buffer = nullptr;
    if (send_release) {
        wl_buffer_send_release(buf);
    }
}

bool Compositor::client_has_xdg_surface(struct wl_client *client) const {
    const SurfaceRecord *s = nullptr;
    wl_list_for_each(s, &surfaces_, link) {
        if (s->resource && wl_resource_get_client(s->resource) == client &&
            (s->xdg_surface || s->layer_surface)) {
            return true;
        }
    }
    return false;
}

void Compositor::unmap_surface(SurfaceRecord *surf) {
    if (!surf) {
        return;
    }
    dismiss_child_popups(surf);
    if (pre_popup_keyboard_focus_ == surf) {
        pre_popup_keyboard_focus_ = nullptr;
    }
    gfx::Rect old_rect = window_frame_rect(surf);
    if (grab_.surface == surf) {
        cancel_window_grab();
    }
    if (hovered_surface_ == surf) {
        hovered_surface_ = nullptr;
    }
    OutputSlot *tex_out = first_active_output();
    if (surf->xdg_surface && surf->xdg_surface->toplevel &&
        surf->xdg_surface->toplevel->titlebar_tex) {
        if (tex_out) {
            tex_out->backend.destroy_texture(surf->xdg_surface->toplevel->titlebar_tex);
        }
        surf->xdg_surface->toplevel->titlebar_tex = nullptr;
        surf->xdg_surface->toplevel->titlebar_dirty = true;
    }
    if (surf->texture) {
        if (tex_out) {
            tex_out->backend.destroy_texture(surf->texture);
        }
        surf->texture = nullptr;
    }
    release_held_dmabuf_buffer(surf, true);
    if (surf->cursor_sprite) {
        free(surf->cursor_sprite);
        surf->cursor_sprite = nullptr;
    }
    surf->buf_width = 0;
    surf->buf_height = 0;
    surf->src_rect = gfx::Rect{0, 0, 0, 0};
    surf->width = 0;
    surf->height = 0;

    if (surf == cursor_surface_) {
        restore_default_cursor();
    }

    bool was_mapped = surf->mapped;
    OutputSlot *layer_out = nullptr;
    if (surf->layer_surface) {
        layer_out = (surf->layer_surface->output && surf->layer_surface->output->active)
                        ? surf->layer_surface->output
                        : first_active_output();
    }
    if (surf->mapped) {
        notify_shell_toplevel_closed(surf);
        surf->mapped = false;
        if (mapped_surfaces_ > 0) {
            mapped_surfaces_--;
        }
        update_surface_outputs(surf);
        add_damage_rect(old_rect);
        if (layer_out) {
            arrange_layer_surfaces(layer_out);
        }
    }

    if (initialized_) {
        if (surf == pointer_focus_) {
            pressed_button_count_ = 0;
            set_pointer_focus(nullptr, 0, 0);
            update_pointer_focus(ptr_x_, ptr_y_, monotonic_ms(), false);
        } else if (was_mapped && pressed_button_count_ == 0) {
            update_pointer_focus(ptr_x_, ptr_y_, monotonic_ms(), false);
        }
        if (surf == keyboard_focus_) {
            XdgPopupRecord *top_grab = topmost_grabbed_popup();
            SurfaceRecord *excl_layer = topmost_exclusive_layer_surface(surf);
            if (top_grab && top_grab->xdg_surface && top_grab->xdg_surface->surface &&
                top_grab->xdg_surface->surface != surf &&
                is_surface_visible(top_grab->xdg_surface->surface)) {
                set_keyboard_focus(top_grab->xdg_surface->surface);
            } else if (excl_layer) {
                set_keyboard_focus(excl_layer);
            } else if (pre_popup_keyboard_focus_ && pre_popup_keyboard_focus_ != surf &&
                       is_surface_visible(pre_popup_keyboard_focus_)) {
                SurfaceRecord *restore = pre_popup_keyboard_focus_;
                pre_popup_keyboard_focus_ = nullptr;
                set_keyboard_focus(restore);
            } else {
                set_keyboard_focus(topmost_mapped_surface(surf));
            }
        }
    }
}

bool Compositor::import_surface_buffer(SurfaceRecord *surf, struct wl_resource *buf_res, int32_t dx,
                                       int32_t dy, bool opaque_changed) {
    struct wl_client *client = wl_resource_get_client(surf->resource);
    struct wl_shm_buffer *shm = wl_shm_buffer_get(buf_res);
    if (!shm) {
        if (!wl_resource_instance_of(buf_res, &wl_buffer_interface, dmabuf_buffer_impl())) {
            wl_client_post_implementation_error(client, "unsupported wl_buffer type");
            return false;
        }
        auto *dbuf = static_cast<DmabufBuffer *>(wl_resource_get_user_data(buf_res));
        if (!dbuf || !dbuf->valid) {
            wl_client_post_implementation_error(client, "invalid dmabuf wl_buffer");
            return false;
        }
        OutputSlot *tex_out = first_active_output();
        if (!tex_out || !tex_out->backend.supports_dmabuf()) {
            wl_client_post_implementation_error(client, "dmabuf not supported on current backend");
            return false;
        }
        bool was_mapped = surf->mapped;
        int32_t old_w = surf->width;
        int32_t old_h = surf->height;
        gfx::Rect old_src_rect = surf->src_rect;
        gfx::Rect old_rect = window_frame_rect(surf);
        int32_t w = dbuf->params.width;
        int32_t h = dbuf->params.height;
        if (!apply_surface_geometry(surf, w, h)) {
            return false;
        }
        BufferFormat fmt = BufferFormat::Argb8888;
        SurfaceTexture new_tex = tex_out->backend.import_dmabuf(surf->texture, dbuf->params, &fmt);
        if (!new_tex) {
            wl_client_post_no_memory(client);
            return false;
        }
        release_held_dmabuf_buffer(surf, surf->held_dmabuf_buffer != buf_res);
        if (buf_res != surf->held_dmabuf_buffer) {
            surf->held_dmabuf_buffer = buf_res;
            surf->held_dmabuf_destroy.notify = &Compositor::on_held_dmabuf_destroy;
            wl_resource_add_destroy_listener(buf_res, &surf->held_dmabuf_destroy);
        }
        surf->texture = new_tex;
        surf->format = fmt;
        bool is_popup = is_popup_surface(surf);
        bool is_layer = is_layer_surface(surf);
        if (is_popup) {
            sync_popup_global_position(surf);
        } else if (is_layer) {
            surf->x = surf->layer_surface->configured_x;
            surf->y = surf->layer_surface->configured_y;
            surf->placed = true;
        } else if (!surf->placed) {
            place_surface_default(surf);
        }
        if (!is_popup && !is_layer) {
            surf->x += dx;
            surf->y += dy;
        }
        if (!surf->mapped) {
            surf->mapped = true;
            mapped_surfaces_++;
        }
        committed_buffers_++;
        on_xdg_surface_commit_post_buffer(surf, old_w, old_h);
        on_layer_surface_commit_post_buffer(surf);
        if (!was_mapped && surf->xdg_surface && surf->xdg_surface->toplevel) {
            notify_shell_toplevel_changed(surf);
        }
        if (is_popup && !was_mapped) {
            raise_surface(surf);
        }
        update_surface_outputs(surf);
        gfx::Rect new_rect = window_frame_rect(surf);
        bool src_changed = (old_src_rect.x != surf->src_rect.x || old_src_rect.y != surf->src_rect.y ||
                            old_src_rect.w != surf->src_rect.w || old_src_rect.h != surf->src_rect.h);
        if (was_mapped && (old_rect.x != new_rect.x || old_rect.y != new_rect.y ||
                           old_rect.w != new_rect.w || old_rect.h != new_rect.h || src_changed)) {
            add_damage_rect(old_rect);
        }
        add_damage_rect(new_rect);
        if (!was_mapped && is_surface_visible(surf)) {
            if (is_layer) {
                if (surf->layer_surface->kb_interactivity ==
                        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
                    (surf->layer_surface->layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP ||
                     surf->layer_surface->layer == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY)) {
                    set_keyboard_focus(surf);
                }
            } else if (!is_popup) {
                if (!topmost_exclusive_layer_surface()) {
                    set_keyboard_focus(surf);
                }
            } else if (surf->xdg_surface && surf->xdg_surface->popup &&
                       surf->xdg_surface->popup->grabbed &&
                       surf->xdg_surface->popup == topmost_grabbed_popup()) {
                set_keyboard_focus(surf);
            }
        }
        if (pressed_button_count_ == 0) {
            update_pointer_focus(ptr_x_, ptr_y_, monotonic_ms(), false);
        }
        if (verbose_) {
            printf("[COMP] dmabuf commit %dx%d fmt=%s pos=%d,%d mapped=%zu\n", w, h,
                   fmt == BufferFormat::Argb8888 ? "argb8888" : "xrgb8888", surf->x, surf->y,
                   mapped_surfaces_);
            fflush(stdout);
        }
        return true;
    }

    release_held_dmabuf_buffer(surf, true);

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
    /* Cursor surfaces only need a straight-alpha CursorSprite and must not map as windows. */
    if (surf->is_cursor) {
        if ((w % surf->scale) != 0 || (h % surf->scale) != 0) {
            wl_resource_post_error(surf->resource, WL_SURFACE_ERROR_INVALID_SIZE,
                                   "buffer size %dx%d not divisible by scale %d", w, h,
                                   surf->scale);
            return false;
        }
        wl_shm_buffer_begin_access(shm);
        void *data = wl_shm_buffer_get_data(shm);
        gfx::CursorSprite *sp =
            copy_cursor_sprite_from_shm(data, w, h, static_cast<uint32_t>(stride), fmt);
        wl_shm_buffer_end_access(shm);
        wl_buffer_send_release(buf_res);

        free(surf->cursor_sprite);
        surf->cursor_sprite = sp;
        surf->buf_width = w;
        surf->buf_height = h;
        surf->width = w / surf->scale;
        surf->height = h / surf->scale;
        surf->format = fmt;
        committed_buffers_++;
        if (surf == cursor_surface_) {
            apply_cursor_surface();
        }
        return true;
    }

    /* Roleless surfaces on xdg-shell or layer-shell clients (e.g. a cursor surface committed
     * before wl_pointer.set_cursor) must not map as windows or steal keyboard/pointer focus. */
    if (!surf->xdg_surface && !surf->layer_surface && !surf->lock_surface &&
        client_has_xdg_surface(client)) {
        if (!apply_surface_geometry(surf, w, h)) {
            return false;
        }
        gfx::CursorSprite *sp = nullptr;
        if (w <= gfx::CURSOR_MAX_DIM && h <= gfx::CURSOR_MAX_DIM) {
            wl_shm_buffer_begin_access(shm);
            void *data = wl_shm_buffer_get_data(shm);
            sp = copy_cursor_sprite_from_shm(data, w, h, static_cast<uint32_t>(stride), fmt);
            wl_shm_buffer_end_access(shm);
        }
        wl_buffer_send_release(buf_res);
        free(surf->cursor_sprite);
        surf->cursor_sprite = sp;
        surf->format = fmt;
        committed_buffers_++;
        return true;
    }

    bool was_mapped = surf->mapped;
    int32_t old_w = surf->width;
    int32_t old_h = surf->height;
    int32_t old_buf_w = surf->buf_width;
    int32_t old_buf_h = surf->buf_height;
    gfx::Rect old_src_rect = surf->src_rect;
    gfx::Rect old_rect = window_frame_rect(surf);

    if (!apply_surface_geometry(surf, w, h)) {
        return false;
    }

    OutputSlot *tex_out = first_active_output();
    if (!tex_out) {
        wl_client_post_no_memory(client);
        return false;
    }

    bool same_layout = (surf->texture != nullptr && old_buf_w == w && old_buf_h == h &&
                        surf->format == fmt);
    bool has_explicit_damage =
        surf->pending_surface_damage.active || surf->pending_buffer_damage.active;
    gfx::Rect damage_rect{0, 0, w, h};
    const gfx::Rect *damage_ptr = nullptr;
    bool skip_upload = false;

    if (same_layout && has_explicit_damage) {
        gfx::Rect s_dmg{0, 0, 0, 0};
        if (surf->pending_surface_damage.active) {
            if (surf->width > 0 && surf->height > 0 && surf->width == w && surf->height == h &&
                !surf->vp_has_src) {
                s_dmg = clamp_box(surf->pending_surface_damage.x0, surf->pending_surface_damage.y0,
                                  surf->pending_surface_damage.x1, surf->pending_surface_damage.y1,
                                  w, h);
            } else {
                int64_t lw = surf->width > 0 ? surf->width : 1;
                int64_t lh = surf->height > 0 ? surf->height : 1;
                int64_t sx0 = surf->src_rect.x +
                              (surf->pending_surface_damage.x0 * surf->src_rect.w) / lw;
                int64_t sy0 = surf->src_rect.y +
                              (surf->pending_surface_damage.y0 * surf->src_rect.h) / lh;
                int64_t sx1 = surf->src_rect.x +
                              (surf->pending_surface_damage.x1 * surf->src_rect.w + lw - 1) / lw;
                int64_t sy1 = surf->src_rect.y +
                              (surf->pending_surface_damage.y1 * surf->src_rect.h + lh - 1) / lh;
                s_dmg = clamp_box(sx0, sy0, sx1, sy1, w, h);
            }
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
    gfx::CursorSprite *small_sprite = nullptr;
    if (!skip_upload) {
        wl_shm_buffer_begin_access(shm);
        void *data = wl_shm_buffer_get_data(shm);
        new_tex = tex_out->backend.upload_shm(surf->texture, data, w, h,
                                              static_cast<uint32_t>(stride), fmt, damage_ptr);
        if (new_tex && w <= gfx::CURSOR_MAX_DIM && h <= gfx::CURSOR_MAX_DIM) {
            small_sprite =
                copy_cursor_sprite_from_shm(data, w, h, static_cast<uint32_t>(stride), fmt);
        }
        wl_shm_buffer_end_access(shm);
        if (!new_tex) {
            free(small_sprite);
            wl_client_post_no_memory(client);
            return false;
        }
        free(surf->cursor_sprite);
        surf->cursor_sprite = small_sprite;
    }

    wl_buffer_send_release(buf_res);

    surf->texture = new_tex;
    surf->format = fmt;
    bool is_popup = is_popup_surface(surf);
    bool is_layer = is_layer_surface(surf);
    if (is_popup) {
        sync_popup_global_position(surf);
    } else if (is_layer) {
        surf->x = surf->layer_surface->configured_x;
        surf->y = surf->layer_surface->configured_y;
        surf->placed = true;
    } else if (!surf->placed) {
        place_surface_default(surf);
    }
    if (!is_popup && !is_layer) {
        surf->x += dx;
        surf->y += dy;
    }
    if (!surf->mapped) {
        surf->mapped = true;
        mapped_surfaces_++;
    }
    committed_buffers_++;

    on_xdg_surface_commit_post_buffer(surf, old_w, old_h);
    on_layer_surface_commit_post_buffer(surf);
    if (!was_mapped && surf->xdg_surface && surf->xdg_surface->toplevel) {
        notify_shell_toplevel_changed(surf);
    }
    if (is_popup && !was_mapped) {
        raise_surface(surf);
    }
    update_surface_outputs(surf);

    gfx::Rect new_rect = window_frame_rect(surf);
    bool src_changed = (old_src_rect.x != surf->src_rect.x || old_src_rect.y != surf->src_rect.y ||
                        old_src_rect.w != surf->src_rect.w || old_src_rect.h != surf->src_rect.h);
    bool moved_or_resized = (!was_mapped || old_rect.x != new_rect.x || old_rect.y != new_rect.y ||
                             old_rect.w != new_rect.w || old_rect.h != new_rect.h || src_changed);
    if (moved_or_resized || !same_layout || !has_explicit_damage || opaque_changed) {
        if (was_mapped) {
            add_damage_rect(old_rect);
        }
        add_damage_rect(new_rect);
    } else if (!skip_upload) {
        if (surf->width == w && surf->height == h && !surf->vp_has_src) {
            add_damage_rect(gfx::Rect{surf->x + damage_rect.x, surf->y + damage_rect.y,
                                      damage_rect.w, damage_rect.h});
        } else if (surf->src_rect.w > 0 && surf->src_rect.h > 0) {
            gfx::Rect sub = damage_rect.intersect(surf->src_rect);
            if (!sub.empty()) {
                int64_t lx0 = (static_cast<int64_t>(sub.x - surf->src_rect.x) * surf->width) /
                              surf->src_rect.w;
                int64_t ly0 = (static_cast<int64_t>(sub.y - surf->src_rect.y) * surf->height) /
                              surf->src_rect.h;
                int64_t lx1 = (static_cast<int64_t>(sub.right() - surf->src_rect.x) * surf->width +
                               surf->src_rect.w - 1) /
                              surf->src_rect.w;
                int64_t ly1 = (static_cast<int64_t>(sub.bottom() - surf->src_rect.y) * surf->height +
                               surf->src_rect.h - 1) /
                              surf->src_rect.h;
                gfx::Rect ldmg = clamp_box(lx0, ly0, lx1, ly1, surf->width, surf->height);
                if (!ldmg.empty()) {
                    add_damage_rect(
                        gfx::Rect{surf->x + ldmg.x, surf->y + ldmg.y, ldmg.w, ldmg.h});
                }
            }
        }
    }

    if (!was_mapped && is_surface_visible(surf)) {
        if (surf->lock_surface) {
            set_keyboard_focus(surf);
            update_pointer_focus(ptr_x_, ptr_y_, monotonic_ms(), false);
        } else if (is_layer) {
            if (surf->layer_surface->kb_interactivity ==
                    ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
                (surf->layer_surface->layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP ||
                 surf->layer_surface->layer == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY)) {
                set_keyboard_focus(surf);
            }
        } else if (!is_popup) {
            if (!topmost_exclusive_layer_surface()) {
                set_keyboard_focus(surf);
            }
        } else if (surf->xdg_surface && surf->xdg_surface->popup &&
                   surf->xdg_surface->popup->grabbed &&
                   surf->xdg_surface->popup == topmost_grabbed_popup()) {
            set_keyboard_focus(surf);
        }
    }
    if (moved_or_resized && pressed_button_count_ == 0) {
        update_pointer_focus(ptr_x_, ptr_y_, monotonic_ms(), false);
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

void Compositor::on_held_dmabuf_destroy(struct wl_listener *listener, void *data) {
    (void)data;
    SurfaceRecord *surf = wl_container_of(listener, surf, held_dmabuf_destroy);
    wl_list_remove(&surf->held_dmabuf_destroy.link);
    wl_list_init(&surf->held_dmabuf_destroy.link);
    surf->held_dmabuf_buffer = nullptr;
}

void Compositor::on_frame_callback_destroy(struct wl_resource *resource) {
    auto *node = static_cast<FrameCallbackNode *>(wl_resource_get_user_data(resource));
    if (node) {
        wl_list_remove(&node->link);
        free(node);
    }
}

void Compositor::on_resource_node_destroy(struct wl_resource *resource) {
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (node) {
        wl_list_remove(&node->link);
        free(node);
    }
}

void Compositor::on_output_resource_destroy(struct wl_resource *resource) {
    auto *node = static_cast<OutputResourceNode *>(wl_resource_get_user_data(resource));
    if (node) {
        if (node->slot) {
            XdgOutputNode *xnode = nullptr;
            wl_list_for_each(xnode, &node->slot->xdg_outputs, link) {
                if (xnode->wl_output_resource == resource) {
                    xnode->wl_output_resource = nullptr;
                }
            }
        }
        wl_list_remove(&node->link);
        free(node);
    }
}

void Compositor::seat_get_pointer(struct wl_client *client, struct wl_resource *resource,
                                  uint32_t id) {
    auto *seat_node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!seat_node || !seat_node->comp) {
        return;
    }
    Compositor *self = seat_node->comp;
    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &wl_pointer_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<ResourceNode *>(calloc(1, sizeof(ResourceNode)));
    if (!node) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    node->comp = self;
    node->resource = res;
    wl_list_insert(self->pointer_resources_.prev, &node->link);

    static struct wl_pointer_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.set_cursor = &Compositor::pointer_set_cursor;
        impl.release = &Compositor::pointer_release;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, node, &Compositor::on_resource_node_destroy);

    /* If this client already owns pointer focus, immediately deliver enter + frame. */
    if (self->pointer_focus_ && wl_resource_get_client(self->pointer_focus_->resource) == client) {
        wl_fixed_t sx = wl_fixed_from_int(self->ptr_x_ - self->pointer_focus_->x);
        wl_fixed_t sy = wl_fixed_from_int(self->ptr_y_ - self->pointer_focus_->y);
        wl_pointer_send_enter(res, self->pointer_enter_serial_, self->pointer_focus_->resource, sx,
                              sy);
        send_pointer_frame(res);
    }
}

void Compositor::seat_get_keyboard(struct wl_client *client, struct wl_resource *resource,
                                   uint32_t id) {
    auto *seat_node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!seat_node || !seat_node->comp) {
        return;
    }
    Compositor *self = seat_node->comp;
    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &wl_keyboard_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<ResourceNode *>(calloc(1, sizeof(ResourceNode)));
    if (!node) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    node->comp = self;
    node->resource = res;
    wl_list_insert(self->keyboard_resources_.prev, &node->link);

    static struct wl_keyboard_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.release = &Compositor::keyboard_release;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, node, &Compositor::on_resource_node_destroy);

    self->send_keyboard_keymap(res);
    if (ver >= WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION) {
        wl_keyboard_send_repeat_info(res, self->repeat_rate_, self->repeat_delay_);
    }
    if (self->keyboard_focus_ &&
        wl_resource_get_client(self->keyboard_focus_->resource) == client) {
        uint32_t serial = wl_display_next_serial(self->display_);
        self->send_keyboard_enter_to(res, self->keyboard_focus_, serial);
    }
}

void Compositor::seat_get_touch(struct wl_client *client, struct wl_resource *resource,
                                uint32_t id) {
    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &wl_touch_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(res, get_touch_impl(), nullptr, nullptr);
}

void Compositor::seat_release(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::pointer_set_cursor(struct wl_client *client, struct wl_resource *resource,
                                    uint32_t serial, struct wl_resource *surface, int32_t hotspot_x,
                                    int32_t hotspot_y) {
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    Compositor *self = node->comp;
    if (!self->pointer_focus_ || wl_resource_get_client(self->pointer_focus_->resource) != client ||
        serial != self->pointer_enter_serial_) {
        return;
    }

    if (!surface) {
        self->cursor_surface_ = nullptr;
        self->cursor_hot_x_ = 0;
        self->cursor_hot_y_ = 0;
        self->cursor_client_controlled_ = true;
        self->apply_cursor_surface();
        return;
    }

    auto *csurf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(surface));
    if (!csurf || csurf->comp != self) {
        return;
    }
    if (csurf->xdg_surface || csurf->layer_surface) {
        wl_resource_post_error(resource, WL_POINTER_ERROR_ROLE,
                               "surface already has a shell role");
        return;
    }

    csurf->is_cursor = true;
    if (csurf->mapped) {
        /* Unmap from normal window stacking without freeing its cached cursor_sprite. */
        gfx::Rect old_rect = self->surface_rect(csurf);
        if (self->hovered_surface_ == csurf) {
            self->hovered_surface_ = nullptr;
        }
        if (self->grab_.surface == csurf) {
            self->cancel_window_grab();
        }
        if (self->pre_popup_keyboard_focus_ == csurf) {
            self->pre_popup_keyboard_focus_ = nullptr;
        }
        OutputSlot *tex_out = self->first_active_output();
        if (csurf->texture && tex_out) {
            tex_out->backend.destroy_texture(csurf->texture);
            csurf->texture = nullptr;
        }
        csurf->mapped = false;
        if (self->mapped_surfaces_ > 0) {
            self->mapped_surfaces_--;
        }
        self->update_surface_outputs(csurf);
        self->add_damage_rect(old_rect);

        if (self->initialized_) {
            if (csurf == self->pointer_focus_) {
                self->pressed_button_count_ = 0;
                self->set_pointer_focus(nullptr, 0, 0);
                self->update_pointer_focus(self->ptr_x_, self->ptr_y_, monotonic_ms(), false);
            } else if (self->pressed_button_count_ == 0) {
                self->update_pointer_focus(self->ptr_x_, self->ptr_y_, monotonic_ms(), false);
            }
            if (csurf == self->keyboard_focus_) {
                XdgPopupRecord *top_grab = self->topmost_grabbed_popup();
                if (top_grab && top_grab->xdg_surface && top_grab->xdg_surface->surface &&
                    top_grab->xdg_surface->surface != csurf &&
                    self->is_surface_visible(top_grab->xdg_surface->surface)) {
                    self->set_keyboard_focus(top_grab->xdg_surface->surface);
                } else if (self->pre_popup_keyboard_focus_ &&
                           self->pre_popup_keyboard_focus_ != csurf &&
                           self->is_surface_visible(self->pre_popup_keyboard_focus_)) {
                    SurfaceRecord *restore = self->pre_popup_keyboard_focus_;
                    self->pre_popup_keyboard_focus_ = nullptr;
                    self->set_keyboard_focus(restore);
                } else {
                    self->set_keyboard_focus(self->topmost_mapped_surface(csurf));
                }
            }
        }
    }
    self->cursor_surface_ = csurf;
    self->cursor_hot_x_ = hotspot_x;
    self->cursor_hot_y_ = hotspot_y;
    self->cursor_client_controlled_ = true;
    self->apply_cursor_surface();
}

void Compositor::pointer_release(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::keyboard_release(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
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
    bool geom_props_changed =
        (surf->scale != surf->pending_scale) || (surf->vp_has_src != surf->pending_vp_has_src) ||
        (surf->vp_has_dst != surf->pending_vp_has_dst) ||
        (surf->pending_vp_has_src &&
         (surf->vp_src_x != surf->pending_vp_src_x || surf->vp_src_y != surf->pending_vp_src_y ||
          surf->vp_src_w != surf->pending_vp_src_w || surf->vp_src_h != surf->pending_vp_src_h)) ||
        (surf->pending_vp_has_dst &&
         (surf->vp_dst_w != surf->pending_vp_dst_w || surf->vp_dst_h != surf->pending_vp_dst_h));

    surf->scale = surf->pending_scale;
    surf->transform = surf->pending_transform;
    surf->vp_has_src = surf->pending_vp_has_src;
    surf->vp_src_x = surf->pending_vp_src_x;
    surf->vp_src_y = surf->pending_vp_src_y;
    surf->vp_src_w = surf->pending_vp_src_w;
    surf->vp_src_h = surf->pending_vp_src_h;
    surf->vp_has_dst = surf->pending_vp_has_dst;
    surf->vp_dst_w = surf->pending_vp_dst_w;
    surf->vp_dst_h = surf->pending_vp_dst_h;

    bool opaque_changed = !surf->opaque_region.equals(surf->pending_opaque_region);
    bool input_changed = (surf->has_input_region != surf->pending_has_input_region) ||
                         !surf->input_region.equals(surf->pending_input_region);
    surf->opaque_region = surf->pending_opaque_region;
    surf->has_input_region = surf->pending_has_input_region;
    surf->input_region = surf->pending_input_region;

    if (!wl_list_empty(&surf->pending_frame_callbacks)) {
        wl_list_insert_list(surf->committed_frame_callbacks.prev, &surf->pending_frame_callbacks);
        wl_list_init(&surf->pending_frame_callbacks);
    }

    self->on_xdg_surface_commit_pre_buffer(surf);
    self->on_layer_surface_commit_pre_buffer(surf);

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
    } else if (surf->mapped && !surf->is_cursor) {
        if (geom_props_changed) {
            gfx::Rect old_rect = self->window_frame_rect(surf);
            int32_t old_w = surf->width;
            int32_t old_h = surf->height;
            if (!self->apply_surface_geometry(surf, surf->buf_width, surf->buf_height)) {
                surf->pending_surface_damage.reset();
                surf->pending_buffer_damage.reset();
                return;
            }
            self->on_xdg_surface_commit_post_buffer(surf, old_w, old_h);
            self->update_surface_outputs(surf);
            self->add_damage_rect(old_rect);
            self->add_damage_rect(self->window_frame_rect(surf));
            if (self->pressed_button_count_ == 0) {
                self->update_pointer_focus(self->ptr_x_, self->ptr_y_, monotonic_ms(), false);
            }
        } else if (opaque_changed) {
            self->add_damage_rect(self->surface_rect(surf));
        } else if (surf->pending_surface_damage.active || surf->pending_buffer_damage.active) {
            gfx::Rect s_dmg{0, 0, 0, 0};
            if (surf->pending_surface_damage.active) {
                s_dmg = clamp_box(surf->pending_surface_damage.x0, surf->pending_surface_damage.y0,
                                  surf->pending_surface_damage.x1, surf->pending_surface_damage.y1,
                                  surf->width, surf->height);
            }
            gfx::Rect b_dmg{0, 0, 0, 0};
            if (surf->pending_buffer_damage.active && surf->src_rect.w > 0 && surf->src_rect.h > 0) {
                gfx::Rect b_raw = clamp_box(surf->pending_buffer_damage.x0,
                                            surf->pending_buffer_damage.y0,
                                            surf->pending_buffer_damage.x1,
                                            surf->pending_buffer_damage.y1, surf->buf_width,
                                            surf->buf_height)
                                      .intersect(surf->src_rect);
                if (!b_raw.empty()) {
                    int64_t lx0 = (static_cast<int64_t>(b_raw.x - surf->src_rect.x) * surf->width) /
                                  surf->src_rect.w;
                    int64_t ly0 = (static_cast<int64_t>(b_raw.y - surf->src_rect.y) * surf->height) /
                                  surf->src_rect.h;
                    int64_t lx1 = (static_cast<int64_t>(b_raw.right() - surf->src_rect.x) *
                                       surf->width +
                                   surf->src_rect.w - 1) /
                                  surf->src_rect.w;
                    int64_t ly1 = (static_cast<int64_t>(b_raw.bottom() - surf->src_rect.y) *
                                       surf->height +
                                   surf->src_rect.h - 1) /
                                  surf->src_rect.h;
                    b_dmg = clamp_box(lx0, ly0, lx1, ly1, surf->width, surf->height);
                }
            }
            gfx::Rect combined = rect_union(s_dmg, b_dmg);
            if (!combined.empty()) {
                self->add_damage_rect(
                    gfx::Rect{surf->x + combined.x, surf->y + combined.y, combined.w, combined.h});
            }
        }
    }

    if (input_changed && surf->mapped && !surf->is_cursor && self->pressed_button_count_ == 0) {
        self->update_pointer_focus(self->ptr_x_, self->ptr_y_, monotonic_ms(), false);
    }

    surf->pending_surface_damage.reset();
    surf->pending_buffer_damage.reset();

    if (!wl_list_empty(&surf->committed_frame_callbacks)) {
        OutputSlot *out = self->output_for_surface(surf);
        if (out) {
            out->dirty = true;
        }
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
    if (surf->viewport) {
        surf->viewport->surface = nullptr;
        surf->viewport = nullptr;
    }
    if (surf->fractional_scale) {
        surf->fractional_scale->surface = nullptr;
        surf->fractional_scale = nullptr;
    }
    if (surf->comp) {
        surf->comp->detach_pending_buffer(surf);
        surf->comp->release_held_dmabuf_buffer(surf, false);
        surf->comp->unmap_surface(surf);
        surf->comp->cleanup_surface_xdg(surf);
        surf->comp->cleanup_surface_layer(surf);
        surf->comp->cleanup_surface_lock(surf);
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
    free(surf->cursor_sprite);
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
    wl_list_init(&surf->held_dmabuf_destroy.link);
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

void Compositor::bind_output(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    auto *slot = static_cast<OutputSlot *>(data);
    if (!slot || !slot->comp) {
        return;
    }
    Compositor *self = slot->comp;
    uint32_t bound_ver = version < 4u ? version : 4u;
    struct wl_resource *res =
        wl_resource_create(client, &wl_output_interface, static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<OutputResourceNode *>(calloc(1, sizeof(OutputResourceNode)));
    if (!node) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    node->comp = self;
    node->slot = slot->active ? slot : nullptr;
    node->resource = res;
    wl_list_init(&node->link);
    if (slot->active) {
        wl_list_insert(slot->clients.prev, &node->link);
    }
    wl_resource_set_implementation(res, get_output_impl(), node,
                                   &Compositor::on_output_resource_destroy);
    if (slot->active) {
        self->send_output_info(slot, res, true);

        /* Emit enter for any already-mapped surfaces of this client overlapping this output. */
        uint32_t bit = 1u << slot->slot_index;
        SurfaceRecord *surf = nullptr;
        wl_list_for_each(surf, &self->surfaces_, link) {
            if (wl_resource_get_client(surf->resource) == client &&
                (surf->entered_outputs_mask & bit) != 0) {
                wl_surface_send_enter(surf->resource, res);
            }
        }
    }
}

void Compositor::bind_seat(struct wl_client *client, void *data, uint32_t version, uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 7u ? version : 7u;
    struct wl_resource *res =
        wl_resource_create(client, &wl_seat_interface, static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<ResourceNode *>(calloc(1, sizeof(ResourceNode)));
    if (!node) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    node->comp = self;
    node->resource = res;
    wl_list_insert(self->seat_resources_.prev, &node->link);

    static struct wl_seat_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.get_pointer = &Compositor::seat_get_pointer;
        impl.get_keyboard = &Compositor::seat_get_keyboard;
        impl.get_touch = &Compositor::seat_get_touch;
        impl.release = &Compositor::seat_release;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, node, &Compositor::on_resource_node_destroy);

    wl_seat_send_capabilities(res, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    if (bound_ver >= WL_SEAT_NAME_SINCE_VERSION) {
        wl_seat_send_name(res, "seat0");
    }
}

void Compositor::dmabuf_buffer_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_dmabuf_buffer_destroy(struct wl_resource *resource) {
    auto *dbuf = static_cast<DmabufBuffer *>(wl_resource_get_user_data(resource));
    if (!dbuf) {
        return;
    }
    for (int i = 0; i < dbuf->params.plane_count && i < 4; i++) {
        if (dbuf->params.fds[i] >= 0) {
            close(dbuf->params.fds[i]);
            dbuf->params.fds[i] = -1;
        }
    }
    free(dbuf);
}

void Compositor::dmabuf_params_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_dmabuf_params_destroy(struct wl_resource *resource) {
    auto *rec = static_cast<DmabufParamsRecord *>(wl_resource_get_user_data(resource));
    if (!rec) {
        return;
    }
    for (int i = 0; i < 4; i++) {
        if (rec->params.fds[i] >= 0) {
            close(rec->params.fds[i]);
            rec->params.fds[i] = -1;
        }
    }
    free(rec);
}

void Compositor::dmabuf_params_add(struct wl_client *client, struct wl_resource *resource,
                                   int32_t fd, uint32_t plane_idx, uint32_t offset, uint32_t stride,
                                   uint32_t modifier_hi, uint32_t modifier_lo) {
    (void)client;
    auto *rec = static_cast<DmabufParamsRecord *>(wl_resource_get_user_data(resource));
    if (!rec) {
        close(fd);
        return;
    }
    if (rec->used) {
        close(fd);
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
                               "params already used");
        return;
    }
    if (plane_idx >= 4u) {
        close(fd);
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_IDX,
                               "plane index %u out of range", plane_idx);
        return;
    }
    if ((rec->plane_mask & (1u << plane_idx)) != 0u) {
        close(fd);
        wl_resource_post_error(resource, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_PLANE_SET,
                               "plane %u already set", plane_idx);
        return;
    }
    rec->plane_mask |= (1u << plane_idx);
    rec->params.fds[plane_idx] = fd;
    rec->params.offsets[plane_idx] = offset;
    rec->params.strides[plane_idx] = stride;
    uint64_t mod = (static_cast<uint64_t>(modifier_hi) << 32) | static_cast<uint64_t>(modifier_lo);
    if (plane_idx == 0u) {
        rec->params.modifier = mod;
    }
}

const void *Compositor::dmabuf_buffer_impl() {
    static struct wl_buffer_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::dmabuf_buffer_destroy;
        ready = true;
    }
    return &impl;
}

bool Compositor::finish_dmabuf_create(Compositor *comp, struct wl_client *client,
                                      struct wl_resource *params_res, DmabufParamsRecord *rec,
                                      uint32_t buffer_id, int32_t width, int32_t height,
                                      uint32_t format, uint32_t flags, bool immed) {
    if (rec->used) {
        wl_resource_post_error(params_res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_ALREADY_USED,
                               "params already used");
        return false;
    }
    rec->used = true;

    if (width <= 0 || height <= 0 || width > MAX_SURFACE_DIM || height > MAX_SURFACE_DIM ||
        static_cast<uint64_t>(width) * static_cast<uint64_t>(height) > MAX_SURFACE_PIXELS) {
        wl_resource_post_error(params_res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_DIMENSIONS,
                               "invalid dmabuf dimensions %dx%d", width, height);
        return false;
    }
    if (format != DMABUF_FOURCC_ARGB8888 && format != DMABUF_FOURCC_XRGB8888) {
        wl_resource_post_error(params_res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_FORMAT,
                               "unsupported dmabuf format 0x%x", format);
        return false;
    }
    if (rec->plane_mask == 0u) {
        wl_resource_post_error(params_res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE,
                               "no planes added");
        return false;
    }
    int plane_count = 0;
    for (int i = 0; i < 4; i++) {
        if ((rec->plane_mask & (1u << i)) != 0u) {
            if (i != plane_count || rec->params.strides[i] == 0u) {
                wl_resource_post_error(params_res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INCOMPLETE,
                                       "non-contiguous or invalid dmabuf planes");
                return false;
            }
            plane_count++;
        }
    }
    if ((flags & (ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_Y_INVERT |
                  ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_INTERLACED |
                  ZWP_LINUX_BUFFER_PARAMS_V1_FLAGS_BOTTOM_FIRST)) != 0u) {
        if (immed) {
            wl_resource_post_error(params_res, ZWP_LINUX_BUFFER_PARAMS_V1_ERROR_INVALID_WL_BUFFER,
                                   "unsupported dmabuf flags 0x%x", flags);
        } else {
            zwp_linux_buffer_params_v1_send_failed(params_res);
        }
        return false;
    }

    auto *dbuf = static_cast<DmabufBuffer *>(calloc(1, sizeof(DmabufBuffer)));
    if (!dbuf) {
        wl_client_post_no_memory(client);
        return false;
    }
    dbuf->comp = comp;
    dbuf->params = rec->params;
    dbuf->params.width = width;
    dbuf->params.height = height;
    dbuf->params.format = format;
    dbuf->params.flags = flags;
    dbuf->params.plane_count = plane_count;
    dbuf->valid = true;
    for (int i = 0; i < 4; i++) {
        rec->params.fds[i] = -1;
    }

    struct wl_resource *buf_res =
        wl_resource_create(client, &wl_buffer_interface, 1, immed ? buffer_id : 0);
    if (!buf_res) {
        for (int i = 0; i < plane_count; i++) {
            if (dbuf->params.fds[i] >= 0) close(dbuf->params.fds[i]);
        }
        free(dbuf);
        wl_client_post_no_memory(client);
        return false;
    }
    wl_resource_set_implementation(buf_res, dmabuf_buffer_impl(), dbuf,
                                   &Compositor::on_dmabuf_buffer_destroy);
    if (!immed) {
        zwp_linux_buffer_params_v1_send_created(params_res, buf_res);
    }
    return true;
}

void Compositor::dmabuf_params_create(struct wl_client *client, struct wl_resource *resource,
                                      int32_t width, int32_t height, uint32_t format,
                                      uint32_t flags) {
    auto *rec = static_cast<DmabufParamsRecord *>(wl_resource_get_user_data(resource));
    if (!rec || !rec->comp) {
        return;
    }
    finish_dmabuf_create(rec->comp, client, resource, rec, 0, width, height, format, flags, false);
}

void Compositor::dmabuf_params_create_immed(struct wl_client *client, struct wl_resource *resource,
                                            uint32_t buffer_id, int32_t width, int32_t height,
                                            uint32_t format, uint32_t flags) {
    auto *rec = static_cast<DmabufParamsRecord *>(wl_resource_get_user_data(resource));
    if (!rec || !rec->comp) {
        return;
    }
    finish_dmabuf_create(rec->comp, client, resource, rec, buffer_id, width, height, format, flags,
                         true);
}

void Compositor::dmabuf_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::dmabuf_create_params(struct wl_client *client, struct wl_resource *resource,
                                      uint32_t params_id) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    int ver = wl_resource_get_version(resource);
    struct wl_resource *pres =
        wl_resource_create(client, &zwp_linux_buffer_params_v1_interface, ver, params_id);
    if (!pres) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *rec = static_cast<DmabufParamsRecord *>(calloc(1, sizeof(DmabufParamsRecord)));
    if (!rec) {
        wl_resource_destroy(pres);
        wl_client_post_no_memory(client);
        return;
    }
    rec->comp = self;
    rec->resource = pres;
    rec->params.modifier = DMABUF_MOD_INVALID;
    for (int i = 0; i < 4; i++) {
        rec->params.fds[i] = -1;
    }

    static struct zwp_linux_buffer_params_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::dmabuf_params_destroy;
        impl.add = &Compositor::dmabuf_params_add;
        impl.create = &Compositor::dmabuf_params_create;
        impl.create_immed = &Compositor::dmabuf_params_create_immed;
        ready = true;
    }
    wl_resource_set_implementation(pres, &impl, rec, &Compositor::on_dmabuf_params_destroy);
}

void Compositor::bind_linux_dmabuf(struct wl_client *client, void *data, uint32_t version,
                                   uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 3u ? version : 3u;
    struct wl_resource *res = wl_resource_create(client, &zwp_linux_dmabuf_v1_interface,
                                                 static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }

    static struct zwp_linux_dmabuf_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::dmabuf_destroy;
        impl.create_params = &Compositor::dmabuf_create_params;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);

    static const uint32_t formats[2] = {DMABUF_FOURCC_ARGB8888, DMABUF_FOURCC_XRGB8888};
    for (size_t i = 0; i < 2; i++) {
        zwp_linux_dmabuf_v1_send_format(res, formats[i]);
        if (bound_ver >= ZWP_LINUX_DMABUF_V1_MODIFIER_SINCE_VERSION) {
            zwp_linux_dmabuf_v1_send_modifier(
                res, formats[i], static_cast<uint32_t>(DMABUF_MOD_INVALID >> 32),
                static_cast<uint32_t>(DMABUF_MOD_INVALID & 0xffffffffu));
            zwp_linux_dmabuf_v1_send_modifier(res, formats[i], 0u, 0u);
        }
    }
}

} // namespace comp
