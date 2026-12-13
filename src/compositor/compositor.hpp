#ifndef BRISA_COMPOSITOR_COMPOSITOR_HPP
#define BRISA_COMPOSITOR_COMPOSITOR_HPP

#include "cursor.hpp"
#include "decoration.hpp"
#include "input.h"
#include "output.hpp"
#include "region.hpp"
#include "snap.hpp"
#include "vt.hpp"

#include <stddef.h>
#include <stdint.h>
#include <wayland-server-core.h>

namespace comp {

constexpr size_t MAX_OUTPUTS = 8;
constexpr uint32_t SCALE_100 = 120u;
constexpr uint32_t SCALE_125 = 150u;
constexpr uint32_t SCALE_150 = 180u;
constexpr uint32_t SCALE_200 = 240u;

struct CompositorConfig {
    const char *socket_name;     /* NULL -> auto ("wayland-0") */
    const char *keymap_name;     /* NULL -> /etc/keymap (fallback "us") */
    gfx::CursorMode cursor_mode; /* Auto, Software, or Hardware */
    int32_t duration_sec;        /* 0 -> run until signal or stop() */
    int32_t repeat_rate;         /* keys/sec (0 -> default 25, <0 -> disable repeat) */
    int32_t repeat_delay;        /* initial repeat delay in ms (0 -> default 400) */
    bool open_evdev;             /* true in production, false in host unit tests */
    bool verbose;                /* log client lifecycle and completed frames */
    bool install_signals;        /* true in production, false in host unit tests */
    bool disable_ssd;            /* true to omit zxdg_decoration_manager_v1 (for CSD fallback tests) */
    bool use_listen_fd;          /* serve listen_fd (bound by the crash-restart keeper) */
    int listen_fd;               /* listening socket for socket_name; owned by the display */
};

struct OutputLayoutInfo {
    uint32_t id;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    int32_t phys_width;
    int32_t phys_height;
    uint32_t scale_120;
    uint32_t refresh_hz;
    char name[32];
};

/* Parameters for xdg_positioner popup placement relative to a parent surface window geometry. */
struct PopupPositionParams {
    int32_t width;
    int32_t height;
    gfx::Rect anchor_rect;
    uint32_t anchor;
    uint32_t gravity;
    uint32_t constraint_adjustment;
    int32_t offset_x;
    int32_t offset_y;
};

/* Solves constrained xdg_popup geometry (flip -> slide -> resize) in parent-local coordinates. */
gfx::Rect solve_popup_geometry(const PopupPositionParams &params, int32_t parent_global_x,
                               int32_t parent_global_y, const gfx::Rect &work_area);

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
    uint64_t key_repeat_ticks;
};

/* Ensures $XDG_RUNTIME_DIR exists (defaulting to /run/user/0 with mode 0700). */
bool ensure_runtime_dir(char *out_dir, size_t out_sz);

/* Core Wayland compositor owning the display socket, event loop, outputs, and input. */
class Compositor {
  public:
    Compositor();
    ~Compositor();

    Compositor(const Compositor &) = delete;
    Compositor &operator=(const Compositor &) = delete;

    bool init(Output output, const CompositorConfig &cfg, int32_t init_x = 0, int32_t init_y = 0,
              uint32_t scale_120 = SCALE_100);
    void destroy();

    /* Dynamic multi-monitor management (returns output id > 0 on add_output success). */
    uint32_t add_output(Output output, int32_t x, int32_t y, uint32_t scale_120 = SCALE_100);
    bool remove_output(uint32_t output_id);
    bool set_output_position(uint32_t output_id, int32_t x, int32_t y);
    bool set_output_scale(uint32_t output_id, uint32_t scale_120);
    size_t output_count() const { return output_count_; }
    OutputLayoutInfo output_layout(size_t index) const;
    uint32_t output_id_at_point(int32_t x, int32_t y) const;
    uint32_t cursor_output_id() const { return output_id_at_point(ptr_x_, ptr_y_); }
    int32_t pointer_x() const { return ptr_x_; }
    int32_t pointer_y() const { return ptr_y_; }

    /* Attaches Linux VT switching (KD_GRAPHICS/K_OFF/VT_PROCESS) if vt_fd is tty1..tty63. */
    bool attach_vt(int vt_fd);

    /* Suspends/resumes DRM outputs and evdev input on VT switch (also testable directly). */
    void suspend_session();
    void resume_session();
    bool session_active() const { return session_active_; }
    bool vt_attached() const { return vt_session_.active(); }
    int vt_number() const { return vt_session_.vt_number(); }

    /* Runs the epoll-backed Wayland event loop until stopped (0% CPU when idle). */
    int run();

    /* Performs one non-blocking or bounded event-loop dispatch step (returns < 0 on error). */
    int step(int timeout_ms);

    void stop();

    /* Feeds a normalized input event directly (used by evdev dispatch and host unit tests). */
    void feed_input_event(const struct gfx_input_event &ev);

    /* Updates bounds and broadcasts wl_output/xdg_output changes (0 = refresh all outputs). */
    void notify_output_changed(uint32_t output_id = 0);

    /* Updates keyboard repeat parameters (keys/sec, delay ms) and notifies bound wl_keyboards. */
    void set_key_repeat(int32_t rate_cps, int32_t delay_ms);
    int32_t repeat_rate() const { return repeat_rate_; }
    int32_t repeat_delay() const { return repeat_delay_; }

    /* Loads a new Brisa keymap (.map name or path) and pushes updated XKB keymaps to keyboards. */
    bool set_keymap(const char *keymap_name);
    const char *keymap_name() const { return input_.keymap.name; }
    const char *ctl_socket_path() const { return ctl_sock_path_; }

    /* Stacking order, placement, focus, and window management helpers. */
    size_t mapped_surface_count() const { return mapped_surfaces_; }
    uint32_t mapped_surface_id_at(size_t z_index) const;
    uint32_t pointer_focus_surface_id() const;
    uint32_t keyboard_focus_surface_id() const;
    bool raise_surface_by_id(uint32_t surface_id);
    bool lower_surface_by_id(uint32_t surface_id);
    bool move_surface_by_id(uint32_t surface_id, int32_t x, int32_t y);
    bool maximize_surface_by_id(uint32_t surface_id);
    bool unmaximize_surface_by_id(uint32_t surface_id);
    bool minimize_surface_by_id(uint32_t surface_id);
    bool restore_surface_by_id(uint32_t surface_id);
    bool close_surface_by_id(uint32_t surface_id);
    bool snap_surface_by_id(uint32_t surface_id, uint32_t zone);
    uint32_t surface_snap_zone(uint32_t surface_id) const;
    bool surface_is_minimized(uint32_t surface_id) const;
    bool surface_is_maximized(uint32_t surface_id) const;
    bool surface_has_ssd(uint32_t surface_id) const;
    bool surface_is_popup(uint32_t surface_id) const;
    size_t active_popup_grab_count() const;
    gfx::Rect surface_geometry_by_id(uint32_t surface_id) const;
    gfx::Rect output_work_area(uint32_t output_id = 0) const;
    bool session_locked() const { return session_locked_; }
    size_t workspace_count() const { return workspace_count_; }
    uint32_t active_workspace_id() const { return active_workspace_id_; }
    uint32_t create_workspace(const char *name = nullptr);
    bool activate_workspace(uint32_t workspace_id);
    bool activate_adjacent_workspace(int delta);
    bool remove_workspace(uint32_t workspace_id);
    bool move_surface_to_workspace(uint32_t surface_id, uint32_t workspace_id);
    uint32_t surface_workspace_id(uint32_t surface_id) const;

    const char *socket_name() const { return socket_name_; }
    const char *runtime_dir() const { return runtime_dir_; }
    const gfx::Cursor &cursor() const { return cursor_; }
    CompositorStats stats() const;
    size_t input_device_count() const { return input_.dev_count; }
    bool running() const { return running_; }

  private:
    static constexpr size_t MAX_PRESSED_KEYS = 32;
    static constexpr size_t MAX_PRESSED_BUTTONS = 16;
    static constexpr size_t MAX_WORKSPACES = 16;

    enum class GrabMode : uint8_t {
        None = 0,
        Move = 1,
        Resize = 2,
        DecoButtonPress = 3,
    };

    struct TrackedFd {
        int fd;
        struct wl_event_source *source;
    };

    struct OutputSlot;

    struct ResourceNode {
        Compositor *comp;
        struct wl_resource *resource;
        struct wl_list link;
    };

    struct OutputResourceNode {
        Compositor *comp;
        OutputSlot *slot;
        struct wl_resource *resource;
        struct wl_list link;
    };

    struct XdgOutputNode {
        Compositor *comp;
        OutputSlot *slot;
        struct wl_resource *resource;
        struct wl_resource *wl_output_resource;
        struct wl_list link;
    };

    struct OutputSlot {
        OutputSlot();

        Compositor *comp;
        uint32_t id;
        uint8_t slot_index;
        bool active;
        Output backend;
        int32_t x;
        int32_t y;
        int32_t width;
        int32_t height;
        gfx::Rect work_area;
        int32_t phys_width;
        int32_t phys_height;
        uint32_t scale_120;
        uint32_t refresh_hz;
        uint32_t mm_width;
        uint32_t mm_height;
        char name[32];

        gfx::Cursor out_cursor;
        bool cursor_attached;

        struct wl_global *global;
        struct wl_list clients;
        struct wl_list xdg_outputs;
        struct wl_list inflight_frame_callbacks;

        Region pending_damage;
        Region prev_damage;
        uint8_t full_repaint_remaining;
        gfx::Rect last_sw_cursor_rect;
        bool cursor_dirty;
        bool dirty;
        bool flip_pending;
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

    struct XdgSurfaceRecord;
    struct XdgToplevelRecord;
    struct XdgPopupRecord;
    struct XdgDecorationRecord;
    struct LayerSurfaceRecord;
    struct SessionLockRecord;

    struct WorkspaceRecord {
        uint32_t id;
        char name[64];
    };

    struct WorkspaceManagerClient {
        Compositor *comp;
        struct wl_resource *resource;
        struct wl_resource *group_res;
        bool stopped;
        bool pending_create;
        char pending_create_name[64];
        uint32_t pending_activate_id;
        uint32_t pending_remove_id;
        struct wl_list link;
    };

    struct WorkspaceHandleNode {
        Compositor *comp;
        WorkspaceManagerClient *client;
        uint32_t workspace_id;
        struct wl_resource *resource;
        bool removed;
        struct wl_list link;
    };
    struct LockSurfaceRecord;
    struct ForeignListClient;
    struct ForeignHandleNode;
    struct ViewportRecord;
    struct FractionalScaleRecord;

    struct SurfaceRecord {
        Compositor *comp;
        struct wl_resource *resource;
        struct wl_list link;
        uint32_t id;

        XdgSurfaceRecord *xdg_surface;
        LayerSurfaceRecord *layer_surface;
        LockSurfaceRecord *lock_surface;
        ViewportRecord *viewport;
        FractionalScaleRecord *fractional_scale;
        uint32_t last_preferred_scale_120;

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
        bool pending_vp_has_src;
        wl_fixed_t pending_vp_src_x;
        wl_fixed_t pending_vp_src_y;
        wl_fixed_t pending_vp_src_w;
        wl_fixed_t pending_vp_src_h;
        bool pending_vp_has_dst;
        int32_t pending_vp_dst_w;
        int32_t pending_vp_dst_h;
        struct wl_list pending_frame_callbacks;

        SurfaceTexture texture;
        struct wl_resource *held_dmabuf_buffer;
        struct wl_listener held_dmabuf_destroy;
        gfx::CursorSprite *cursor_sprite;
        int32_t buf_width;
        int32_t buf_height;
        gfx::Rect src_rect;
        int32_t width;
        int32_t height;
        BufferFormat format;
        int32_t scale;
        int32_t transform;
        bool vp_has_src;
        wl_fixed_t vp_src_x;
        wl_fixed_t vp_src_y;
        wl_fixed_t vp_src_w;
        wl_fixed_t vp_src_h;
        bool vp_has_dst;
        int32_t vp_dst_w;
        int32_t vp_dst_h;
        int32_t x;
        int32_t y;
        bool placed;
        bool mapped;
        bool is_cursor;
        uint32_t entered_outputs_mask;
        Region opaque_region;
        bool has_input_region;
        Region input_region;
        Region render_clip;
        struct wl_list committed_frame_callbacks;
    };

    struct ViewportRecord {
        Compositor *comp;
        SurfaceRecord *surface;
        struct wl_resource *resource;
    };

    struct FractionalScaleRecord {
        Compositor *comp;
        SurfaceRecord *surface;
        struct wl_resource *resource;
    };

    struct XdgSurfaceRecord {
        Compositor *comp;
        SurfaceRecord *surface;
        struct wl_resource *resource;
        XdgToplevelRecord *toplevel;
        XdgPopupRecord *popup;
        bool initial_configure_sent;
        bool has_acked_configure;
        uint32_t last_configure_serial;
        uint32_t acked_serial;
        bool pending_has_geometry;
        gfx::Rect pending_geometry;
        bool has_geometry;
        gfx::Rect geometry;
    };

    struct XdgToplevelRecord {
        XdgSurfaceRecord *xdg_surface;
        struct wl_resource *resource;
        XdgDecorationRecord *decoration;
        char title[128];
        char app_id[128];
        int32_t min_w;
        int32_t min_h;
        int32_t max_w;
        int32_t max_h;
        DecorationMode requested_deco_mode;
        bool has_requested_deco_mode;
        DecorationMode pending_deco_mode;
        DecorationMode decoration_mode;
        bool activated;
        bool maximized;
        bool fullscreen;
        bool resizing;
        bool minimized;
        bool minimized_by_show_desktop;
        bool shell_announced;
        SnapZone snap_zone;
        uint32_t workspace_id;
        uint64_t foreign_gen;
        bool pending_maximized;
        bool pending_fullscreen;
        bool pending_resizing;
        bool has_saved_geom;
        int32_t saved_x;
        int32_t saved_y;
        int32_t saved_w;
        int32_t saved_h;
        bool resize_anchor_active;
        uint32_t resize_anchor_edges;
        int32_t resize_anchor_right;
        int32_t resize_anchor_bottom;
        SurfaceTexture titlebar_tex;
        int32_t titlebar_w;
        int32_t titlebar_phys_w;
        int32_t titlebar_phys_h;
        uint32_t titlebar_scale_120;
        bool titlebar_dirty;
        DecoButton hovered_btn;
    };

    struct XdgDecorationRecord {
        Compositor *comp;
        XdgToplevelRecord *toplevel;
        struct wl_resource *resource;
    };

    struct XdgPopupRecord {
        XdgSurfaceRecord *xdg_surface;
        XdgSurfaceRecord *parent;
        LayerSurfaceRecord *layer_parent;
        struct wl_resource *resource;
        PopupPositionParams pos_params;
        bool reactive;
        bool grabbed;
        bool dismissed;
        gfx::Rect pending_rel_geom;
        gfx::Rect rel_geom;
        struct wl_list grab_link;
    };

    struct LayerSurfaceRecord {
        Compositor *comp;
        SurfaceRecord *surface;
        OutputSlot *output;
        struct wl_resource *resource;
        struct wl_list link;
        char ns[64];

        uint32_t pending_layer;
        uint32_t pending_anchor;
        uint32_t pending_desired_w;
        uint32_t pending_desired_h;
        int32_t pending_exclusive_zone;
        int32_t pending_margin_top;
        int32_t pending_margin_right;
        int32_t pending_margin_bottom;
        int32_t pending_margin_left;
        uint32_t pending_kb_interactivity;

        uint32_t layer;
        uint32_t anchor;
        uint32_t desired_w;
        uint32_t desired_h;
        int32_t exclusive_zone;
        int32_t margin_top;
        int32_t margin_right;
        int32_t margin_bottom;
        int32_t margin_left;
        uint32_t kb_interactivity;

        bool initial_configure_sent;
        bool has_acked_configure;
        bool closed;
        uint32_t last_configure_serial;
        uint32_t acked_serial;
        int32_t configured_x;
        int32_t configured_y;
        uint32_t configured_w;
        uint32_t configured_h;
    };

    struct ForeignListClient {
        Compositor *comp;
        struct wl_resource *resource;
        bool stopped;
        struct wl_list link;
    };

    struct ForeignHandleNode {
        Compositor *comp;
        ForeignListClient *list_client;
        SurfaceRecord *surface;
        struct wl_resource *resource;
        bool closed;
        struct wl_list link;
    };

    struct SessionLockRecord {
        Compositor *comp;
        struct wl_resource *resource;
        bool active;
        bool unlocked;
    };

    struct LockSurfaceRecord {
        Compositor *comp;
        SessionLockRecord *lock;
        SurfaceRecord *surface;
        OutputSlot *output;
        struct wl_resource *resource;
        uint32_t configured_w;
        uint32_t configured_h;
        bool configure_sent;
        bool acked;
        struct wl_list link;
    };

    struct WindowGrab {
        GrabMode mode;
        SurfaceRecord *surface;
        uint32_t button;
        DecoButton deco_btn;
        uint32_t resize_edges;
        int32_t start_ptr_x;
        int32_t start_ptr_y;
        int32_t start_win_x;
        int32_t start_win_y;
        int32_t start_win_w;
        int32_t start_win_h;
        int32_t last_cfg_w;
        int32_t last_cfg_h;
    };

    struct RegionRecord {
        Compositor *comp;
        Region region;
    };

    struct DmabufBuffer {
        Compositor *comp;
        DmabufParams params;
        bool valid;
    };

    struct DmabufParamsRecord {
        Compositor *comp;
        struct wl_resource *resource;
        DmabufParams params;
        uint32_t plane_mask;
        bool used;
    };

    OutputSlot *first_active_output();
    const OutputSlot *first_active_output() const;
    OutputSlot *find_output_by_id(uint32_t id);
    const OutputSlot *find_output_by_id(uint32_t id) const;
    OutputSlot *output_at_point(int32_t x, int32_t y);
    const OutputSlot *output_at_point(int32_t x, int32_t y) const;
    OutputSlot *output_for_surface(const SurfaceRecord *surf);
    const OutputSlot *output_for_surface(const SurfaceRecord *surf) const;
    OutputSlot *output_from_wl_resource(struct wl_resource *wl_output_res);
    gfx::Rect output_slot_rect(const OutputSlot *slot) const;
    gfx::Rect output_work_area_rect(const OutputSlot *slot) const;
    gfx::Rect desktop_bounds() const;
    gfx::Rect output_cursor_local_rect(const OutputSlot *slot) const;

    void clamp_point_to_outputs(int32_t x, int32_t y, int32_t *out_x, int32_t *out_y) const;
    void set_pointer_position(int32_t x, int32_t y);
    void sync_output_cursors(bool sprite_changed);
    void update_desktop_bounds();
    void update_surface_outputs(SurfaceRecord *surf);
    void update_all_surface_outputs();
    uint32_t preferred_scale_for_surface(const SurfaceRecord *surf) const;
    void notify_surface_preferred_scale(SurfaceRecord *surf);
    bool apply_surface_geometry(SurfaceRecord *surf, int32_t buf_w, int32_t buf_h);

    bool is_surface_visible(const SurfaceRecord *surf) const;
    bool is_layer_surface(const SurfaceRecord *surf) const;
    int surface_stack_band(const SurfaceRecord *surf) const;
    bool has_ssd(const SurfaceRecord *surf) const;
    gfx::Rect surface_rect(const SurfaceRecord *surf) const;
    gfx::Rect window_frame_rect(const SurfaceRecord *surf) const;
    void add_damage_rect(const gfx::Rect &r);
    void damage_output(OutputSlot *slot);
    void damage_all();
    void mark_cursor_dirty();

    SurfaceRecord *find_surface_by_id(uint32_t id) const;
    SurfaceRecord *surface_at(int32_t x, int32_t y, int32_t *out_lx, int32_t *out_ly) const;
    WindowHit window_hit_at(int32_t x, int32_t y, SurfaceRecord **out_surf, int32_t *out_lx,
                            int32_t *out_ly) const;
    SurfaceRecord *topmost_mapped_surface(const SurfaceRecord *exclude = nullptr) const;
    void raise_surface(SurfaceRecord *surf);
    void lower_surface(SurfaceRecord *surf);
    void move_surface(SurfaceRecord *surf, int32_t x, int32_t y);

    /* XDG window management, xdg-output & SSD decoration methods (implemented in xdg_wm.cpp). */
    void init_xdg_globals();
    void destroy_xdg_globals();
    void send_xdg_output_info(XdgOutputNode *node, bool initial);
    void broadcast_xdg_output_info(OutputSlot *slot);
    void send_toplevel_configure(SurfaceRecord *surf, int32_t width, int32_t height);
    void send_toplevel_close(SurfaceRecord *surf);
    void set_toplevel_activated(SurfaceRecord *surf, bool activated);
    void set_toplevel_maximized(SurfaceRecord *surf, bool maximized);
    void set_toplevel_fullscreen(SurfaceRecord *surf, bool fullscreen,
                                 OutputSlot *target_output = nullptr);
    void set_toplevel_minimized(SurfaceRecord *surf, bool minimized);
    void ensure_titlebar_texture(SurfaceRecord *surf, uint32_t scale_120);
    void update_deco_hover(SurfaceRecord *surf, WindowHit hit);
    void clear_deco_hover();
    bool snap_toplevel(SurfaceRecord *surf, SnapZone zone);
    void update_drag_snap_preview(int32_t ptr_x, int32_t ptr_y);
    void clear_drag_snap_preview();
    void arm_snap_hover_timer(SurfaceRecord *surf);
    void cancel_snap_hover_timer(bool notify_hide);
    static int on_snap_hover_timer(void *data);
    void begin_interactive_move(SurfaceRecord *surf, uint32_t button);
    void begin_interactive_resize(SurfaceRecord *surf, uint32_t button, uint32_t edges);
    void cancel_window_grab();
    bool handle_grab_motion(int32_t x, int32_t y);
    bool handle_wm_button_press(uint32_t button, uint32_t time_ms);
    bool handle_wm_button_release(uint32_t button, uint32_t time_ms);
    bool handle_wm_shortcut(uint16_t keycode, uint32_t eff_mods);
    void on_xdg_surface_commit_pre_buffer(SurfaceRecord *surf);
    void on_xdg_surface_commit_post_buffer(SurfaceRecord *surf, int32_t old_w, int32_t old_h);
    void cleanup_surface_xdg(SurfaceRecord *surf);

    /* wlr-layer-shell helpers (implemented in layer_shell.cpp). */
    void init_layer_shell_globals();
    void destroy_layer_shell_globals();
    void arrange_layer_surfaces(OutputSlot *slot);
    void arrange_all_layer_surfaces();
    void on_layer_surface_commit_pre_buffer(SurfaceRecord *surf);
    void on_layer_surface_commit_post_buffer(SurfaceRecord *surf);
    void cleanup_surface_layer(SurfaceRecord *surf);
    void close_layer_surfaces_for_output(OutputSlot *slot);
    SurfaceRecord *topmost_exclusive_layer_surface(const SurfaceRecord *exclude = nullptr) const;

    /* Foreign toplevel list & BrisaOS desktop shell protocol (shell_proto.cpp). */
    void init_shell_proto_globals();
    void destroy_shell_proto_globals();

    /* Session lock protocol (ext-session-lock-v1, session_lock.cpp). */
    void init_session_lock_globals();
    void destroy_session_lock_globals();
    bool is_lock_surface(const SurfaceRecord *surf) const;
    SurfaceRecord *topmost_lock_surface(const SurfaceRecord *exclude = nullptr) const;
    void arrange_lock_surfaces();
    void cleanup_surface_lock(SurfaceRecord *surf);
    static void bind_session_lock_manager(struct wl_client *client, void *data, uint32_t version,
                                          uint32_t id);
    static void lock_mgr_destroy(struct wl_client *client, struct wl_resource *resource);
    static void lock_mgr_lock(struct wl_client *client, struct wl_resource *resource, uint32_t id);
    static void on_session_lock_destroy(struct wl_resource *resource);
    static void session_lock_destroy(struct wl_client *client, struct wl_resource *resource);
    static void session_lock_get_lock_surface(struct wl_client *client,
                                              struct wl_resource *resource, uint32_t id,
                                              struct wl_resource *surface_res,
                                              struct wl_resource *output_res);
    static void session_lock_unlock_and_destroy(struct wl_client *client,
                                                struct wl_resource *resource);
    static void on_lock_surface_destroy(struct wl_resource *resource);
    static void lock_surface_destroy(struct wl_client *client, struct wl_resource *resource);
    static void lock_surface_ack_configure(struct wl_client *client, struct wl_resource *resource,
                                           uint32_t serial);

    /* Virtual desktop / workspace protocol (ext-workspace-v1, workspace.cpp). */
    void init_workspace_globals();
    void destroy_workspace_globals();
    int find_workspace_index(uint32_t workspace_id) const;
    void send_workspace_handle_for(WorkspaceManagerClient *wc, size_t ws_idx);
    void broadcast_workspace_states();
    void on_active_workspace_changed();
    static void bind_workspace_manager(struct wl_client *client, void *data, uint32_t version,
                                       uint32_t id);
    static void on_workspace_manager_destroy(struct wl_resource *resource);
    static void workspace_manager_commit(struct wl_client *client, struct wl_resource *resource);
    static void workspace_manager_stop(struct wl_client *client, struct wl_resource *resource);
    static void on_workspace_group_destroy(struct wl_resource *resource);
    static void workspace_group_create_workspace(struct wl_client *client,
                                                 struct wl_resource *resource, const char *name);
    static void workspace_group_destroy(struct wl_client *client, struct wl_resource *resource);
    static void on_workspace_handle_destroy(struct wl_resource *resource);
    static void workspace_handle_destroy(struct wl_client *client, struct wl_resource *resource);
    static void workspace_handle_activate(struct wl_client *client, struct wl_resource *resource);
    static void workspace_handle_deactivate(struct wl_client *client, struct wl_resource *resource);
    static void workspace_handle_assign(struct wl_client *client, struct wl_resource *resource,
                                        struct wl_resource *group_res);
    static void workspace_handle_remove(struct wl_client *client, struct wl_resource *resource);
    void notify_shell_toplevel_changed(SurfaceRecord *surf);
    void notify_shell_toplevel_closed(SurfaceRecord *surf);
    void set_show_desktop(bool enable);
    bool show_desktop_active() const { return show_desktop_active_; }
    bool has_shell_client() const { return !wl_list_empty(&shell_clients_); }
    void broadcast_shell_hotkey(uint32_t action, uint32_t modifiers);
    void broadcast_shell_snap_hover(uint32_t toplevel_id, int32_t x, int32_t y, int32_t w,
                                    int32_t h, bool active);
    void send_foreign_handle_for(ForeignListClient *lc, SurfaceRecord *surf);
    void send_shell_state_to(struct wl_resource *shell_res, SurfaceRecord *surf);

    /* XDG popup placement, stacking, grab, and dismissal helpers (xdg_wm.cpp). */
    bool is_popup_surface(const SurfaceRecord *surf) const;
    SurfaceRecord *popup_root_ancestor(const SurfaceRecord *surf) const;
    bool surface_is_descendant_of(const SurfaceRecord *surf, const SurfaceRecord *ancestor) const;
    void parent_window_origin(const XdgSurfaceRecord *parent, int32_t *out_x,
                              int32_t *out_y) const;
    void send_popup_configure(XdgPopupRecord *popup, bool emit_repositioned, uint32_t token);
    void sync_popup_global_position(SurfaceRecord *surf);
    void sync_child_popups_on_parent_move(SurfaceRecord *parent_surf);
    void restack_child_popups_above(SurfaceRecord *parent_surf);
    void dismiss_popup(XdgPopupRecord *popup);
    void dismiss_child_popups(SurfaceRecord *parent_surf);
    void dismiss_all_grabbed_popups();
    XdgPopupRecord *topmost_grabbed_popup() const;
    bool is_in_grabbed_popup_tree(const SurfaceRecord *surf) const;
    bool handle_popup_key_press(uint16_t keycode);

    void update_pointer_focus(int32_t x, int32_t y, uint32_t time_ms, bool send_motion);
    void set_pointer_focus(SurfaceRecord *surf, int32_t lx, int32_t ly);
    void set_keyboard_focus(SurfaceRecord *surf);
    void restore_default_cursor();
    void apply_cursor_surface();
    void send_keyboard_keymap(struct wl_resource *kbd_res);
    OutputSlot *find_output_by_spec(const char *spec);
    void init_ctl_socket();
    void destroy_ctl_socket();
    bool handle_ctl_line(const char *line, char *resp, size_t resp_cap);
    static int on_ctl_readable(int fd, uint32_t mask, void *data);
    void send_keyboard_enter_to(struct wl_resource *kbd_res, SurfaceRecord *surf, uint32_t serial);
    void send_keyboard_modifiers_to_focused(uint32_t serial);
    bool update_modifier_state(uint16_t keycode, int32_t value, bool *out_changed);
    uint32_t active_gfx_modifiers() const;
    void arm_key_repeat(uint32_t keycode);
    void cancel_key_repeat();

    bool render_output(OutputSlot *slot);
    void render_dirty_outputs();
    void finish_output_frame(OutputSlot *slot);
    void sync_output_fd_sources();
    void clear_output_fd_sources();
    void sync_input_sources();
    void clear_input_sources();
    void drain_input_queue();
    void send_output_info(OutputSlot *slot, struct wl_resource *resource, bool initial);
    void place_surface_default(SurfaceRecord *surf);
    bool client_has_xdg_surface(struct wl_client *client) const;
    void detach_pending_buffer(SurfaceRecord *surf);
    void release_held_dmabuf_buffer(SurfaceRecord *surf, bool send_release);
    void unmap_surface(SurfaceRecord *surf);
    bool import_surface_buffer(SurfaceRecord *surf, struct wl_resource *buf_res, int32_t dx,
                               int32_t dy, bool opaque_changed);

    static int on_drm_readable(int fd, uint32_t mask, void *data);
    static int on_drm_hotplug(int fd, uint32_t mask, void *data);
    static int on_input_readable(int fd, uint32_t mask, void *data);
    static int on_signal(int sig, void *data);
    static int on_vt_release(int sig, void *data);
    static int on_vt_acquire(int sig, void *data);
    static int on_timer(void *data);
    static int on_key_repeat_timer(void *data);

    static void on_client_created(struct wl_listener *listener, void *data);
    static void on_client_destroyed(struct wl_listener *listener, void *data);
    static void on_pending_buffer_destroy(struct wl_listener *listener, void *data);
    static void on_held_dmabuf_destroy(struct wl_listener *listener, void *data);

    static void bind_compositor(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void bind_output(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void bind_seat(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void bind_xdg_wm_base(struct wl_client *client, void *data, uint32_t version,
                                 uint32_t id);
    static void bind_decoration_manager(struct wl_client *client, void *data, uint32_t version,
                                        uint32_t id);
    static void bind_xdg_output_manager(struct wl_client *client, void *data, uint32_t version,
                                        uint32_t id);
    static void bind_viewporter(struct wl_client *client, void *data, uint32_t version, uint32_t id);
    static void bind_fractional_scale_manager(struct wl_client *client, void *data,
                                              uint32_t version, uint32_t id);
    static void bind_layer_shell(struct wl_client *client, void *data, uint32_t version,
                                 uint32_t id);
    static void layer_shell_get_layer_surface(struct wl_client *client,
                                              struct wl_resource *resource, uint32_t id,
                                              struct wl_resource *surface,
                                              struct wl_resource *output, uint32_t layer,
                                              const char *ns);
    static void layer_shell_destroy(struct wl_client *client, struct wl_resource *resource);
    static void layer_surface_set_size(struct wl_client *client, struct wl_resource *resource,
                                       uint32_t width, uint32_t height);
    static void layer_surface_set_anchor(struct wl_client *client, struct wl_resource *resource,
                                         uint32_t anchor);
    static void layer_surface_set_exclusive_zone(struct wl_client *client,
                                                 struct wl_resource *resource, int32_t zone);
    static void layer_surface_set_margin(struct wl_client *client, struct wl_resource *resource,
                                         int32_t top, int32_t right, int32_t bottom, int32_t left);
    static void layer_surface_set_kb_interactivity(struct wl_client *client,
                                                   struct wl_resource *resource, uint32_t mode);
    static void layer_surface_get_popup(struct wl_client *client, struct wl_resource *resource,
                                        struct wl_resource *popup);
    static void layer_surface_ack_configure(struct wl_client *client, struct wl_resource *resource,
                                            uint32_t serial);
    static void layer_surface_destroy(struct wl_client *client, struct wl_resource *resource);
    static void layer_surface_set_layer(struct wl_client *client, struct wl_resource *resource,
                                        uint32_t layer);
    static void on_layer_surface_destroy(struct wl_resource *resource);

    static void bind_foreign_toplevel_list(struct wl_client *client, void *data, uint32_t version,
                                           uint32_t id);
    static void foreign_list_stop(struct wl_client *client, struct wl_resource *resource);
    static void foreign_list_destroy(struct wl_client *client, struct wl_resource *resource);
    static void on_foreign_list_destroy(struct wl_resource *resource);
    static void foreign_handle_destroy(struct wl_client *client, struct wl_resource *resource);
    static void on_foreign_handle_destroy(struct wl_resource *resource);

    static void bind_brisa_shell(struct wl_client *client, void *data, uint32_t version,
                                    uint32_t id);
    static void shell_activate_toplevel(struct wl_client *client, struct wl_resource *resource,
                                        uint32_t toplevel_id);
    static void shell_set_minimized(struct wl_client *client, struct wl_resource *resource,
                                    uint32_t toplevel_id, uint32_t minimized);
    static void shell_set_maximized(struct wl_client *client, struct wl_resource *resource,
                                    uint32_t toplevel_id, uint32_t maximized);
    static void shell_close_toplevel(struct wl_client *client, struct wl_resource *resource,
                                     uint32_t toplevel_id);
    static void shell_set_show_desktop(struct wl_client *client, struct wl_resource *resource,
                                       uint32_t enabled);
    static void shell_snap_toplevel(struct wl_client *client, struct wl_resource *resource,
                                    uint32_t toplevel_id, uint32_t zone);
    static void shell_move_toplevel_workspace(struct wl_client *client,
                                              struct wl_resource *resource, uint32_t toplevel_id,
                                              uint32_t workspace_id);
    static void shell_destroy(struct wl_client *client, struct wl_resource *resource);
    static void bind_linux_dmabuf(struct wl_client *client, void *data, uint32_t version,
                                  uint32_t id);
    static void dmabuf_destroy(struct wl_client *client, struct wl_resource *resource);
    static void dmabuf_create_params(struct wl_client *client, struct wl_resource *resource,
                                     uint32_t params_id);
    static void dmabuf_params_destroy(struct wl_client *client, struct wl_resource *resource);
    static void dmabuf_params_add(struct wl_client *client, struct wl_resource *resource,
                                  int32_t fd, uint32_t plane_idx, uint32_t offset, uint32_t stride,
                                  uint32_t modifier_hi, uint32_t modifier_lo);
    static void dmabuf_params_create(struct wl_client *client, struct wl_resource *resource,
                                     int32_t width, int32_t height, uint32_t format,
                                     uint32_t flags);
    static void dmabuf_params_create_immed(struct wl_client *client, struct wl_resource *resource,
                                           uint32_t buffer_id, int32_t width, int32_t height,
                                           uint32_t format, uint32_t flags);
    static void on_dmabuf_params_destroy(struct wl_resource *resource);
    static void dmabuf_buffer_destroy(struct wl_client *client, struct wl_resource *resource);
    static void on_dmabuf_buffer_destroy(struct wl_resource *resource);
    static const void *dmabuf_buffer_impl();
    static bool finish_dmabuf_create(Compositor *comp, struct wl_client *client,
                                     struct wl_resource *params_res, DmabufParamsRecord *rec,
                                     uint32_t buffer_id, int32_t width, int32_t height,
                                     uint32_t format, uint32_t flags, bool immed);
    static void on_resource_node_destroy(struct wl_resource *resource);
    static void on_output_resource_destroy(struct wl_resource *resource);
    static void on_xdg_output_destroy(struct wl_resource *resource);
    static void on_surface_resource_destroy(struct wl_resource *resource);
    static void on_region_resource_destroy(struct wl_resource *resource);
    static void on_frame_callback_destroy(struct wl_resource *resource);

    static void seat_get_pointer(struct wl_client *client, struct wl_resource *resource,
                                 uint32_t id);
    static void seat_get_keyboard(struct wl_client *client, struct wl_resource *resource,
                                  uint32_t id);
    static void seat_get_touch(struct wl_client *client, struct wl_resource *resource, uint32_t id);
    static void seat_release(struct wl_client *client, struct wl_resource *resource);
    static void pointer_set_cursor(struct wl_client *client, struct wl_resource *resource,
                                   uint32_t serial, struct wl_resource *surface, int32_t hotspot_x,
                                   int32_t hotspot_y);
    static void pointer_release(struct wl_client *client, struct wl_resource *resource);
    static void keyboard_release(struct wl_client *client, struct wl_resource *resource);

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

    /* xdg_wm_base / xdg_surface / xdg_toplevel / xdg_decoration / xdg_output callbacks (xdg_wm.cpp). */
    static void xdg_wm_base_destroy(struct wl_client *client, struct wl_resource *resource);
    static void xdg_wm_base_create_positioner(struct wl_client *client,
                                              struct wl_resource *resource, uint32_t id);
    static void xdg_wm_base_get_xdg_surface(struct wl_client *client, struct wl_resource *resource,
                                            uint32_t id, struct wl_resource *surface);
    static void xdg_wm_base_pong(struct wl_client *client, struct wl_resource *resource,
                                 uint32_t serial);
    static void xdg_surface_destroy(struct wl_client *client, struct wl_resource *resource);
    static void xdg_surface_get_toplevel(struct wl_client *client, struct wl_resource *resource,
                                         uint32_t id);
    static void xdg_surface_get_popup(struct wl_client *client, struct wl_resource *resource,
                                      uint32_t id, struct wl_resource *parent,
                                      struct wl_resource *positioner);
    static void xdg_surface_set_window_geometry(struct wl_client *client,
                                                struct wl_resource *resource, int32_t x, int32_t y,
                                                int32_t width, int32_t height);
    static void xdg_surface_ack_configure(struct wl_client *client, struct wl_resource *resource,
                                          uint32_t serial);
    static void on_xdg_surface_destroy(struct wl_resource *resource);

    static void xdg_toplevel_destroy(struct wl_client *client, struct wl_resource *resource);
    static void xdg_toplevel_set_parent(struct wl_client *client, struct wl_resource *resource,
                                        struct wl_resource *parent);
    static void xdg_toplevel_set_title(struct wl_client *client, struct wl_resource *resource,
                                       const char *title);
    static void xdg_toplevel_set_app_id(struct wl_client *client, struct wl_resource *resource,
                                        const char *app_id);
    static void xdg_toplevel_show_window_menu(struct wl_client *client,
                                              struct wl_resource *resource,
                                              struct wl_resource *seat, uint32_t serial, int32_t x,
                                              int32_t y);
    static void xdg_toplevel_move(struct wl_client *client, struct wl_resource *resource,
                                  struct wl_resource *seat, uint32_t serial);
    static void xdg_toplevel_resize(struct wl_client *client, struct wl_resource *resource,
                                    struct wl_resource *seat, uint32_t serial, uint32_t edges);
    static void xdg_toplevel_set_max_size(struct wl_client *client, struct wl_resource *resource,
                                          int32_t width, int32_t height);
    static void xdg_toplevel_set_min_size(struct wl_client *client, struct wl_resource *resource,
                                          int32_t width, int32_t height);
    static void xdg_toplevel_set_maximized(struct wl_client *client, struct wl_resource *resource);
    static void xdg_toplevel_unset_maximized(struct wl_client *client,
                                             struct wl_resource *resource);
    static void xdg_toplevel_set_fullscreen(struct wl_client *client, struct wl_resource *resource,
                                            struct wl_resource *output);
    static void xdg_toplevel_unset_fullscreen(struct wl_client *client,
                                              struct wl_resource *resource);
    static void xdg_toplevel_set_minimized(struct wl_client *client, struct wl_resource *resource);
    static void on_xdg_toplevel_destroy(struct wl_resource *resource);

    static void xdg_popup_destroy(struct wl_client *client, struct wl_resource *resource);
    static void xdg_popup_grab(struct wl_client *client, struct wl_resource *resource,
                               struct wl_resource *seat, uint32_t serial);
    static void xdg_popup_reposition(struct wl_client *client, struct wl_resource *resource,
                                     struct wl_resource *positioner, uint32_t token);
    static void on_xdg_popup_destroy(struct wl_resource *resource);

    static void deco_mgr_destroy(struct wl_client *client, struct wl_resource *resource);
    static void deco_mgr_get_toplevel_decoration(struct wl_client *client,
                                                 struct wl_resource *resource, uint32_t id,
                                                 struct wl_resource *toplevel);
    static void toplevel_deco_destroy(struct wl_client *client, struct wl_resource *resource);
    static void toplevel_deco_set_mode(struct wl_client *client, struct wl_resource *resource,
                                       uint32_t mode);
    static void toplevel_deco_unset_mode(struct wl_client *client, struct wl_resource *resource);
    static void on_toplevel_deco_destroy(struct wl_resource *resource);

    static void xdg_output_mgr_destroy(struct wl_client *client, struct wl_resource *resource);
    static void xdg_output_mgr_get_xdg_output(struct wl_client *client,
                                              struct wl_resource *resource, uint32_t id,
                                              struct wl_resource *output);
    static void xdg_output_destroy(struct wl_client *client, struct wl_resource *resource);

    static void viewporter_destroy(struct wl_client *client, struct wl_resource *resource);
    static void viewporter_get_viewport(struct wl_client *client, struct wl_resource *resource,
                                        uint32_t id, struct wl_resource *surface);
    static void viewport_destroy(struct wl_client *client, struct wl_resource *resource);
    static void viewport_set_source(struct wl_client *client, struct wl_resource *resource,
                                    wl_fixed_t x, wl_fixed_t y, wl_fixed_t width,
                                    wl_fixed_t height);
    static void viewport_set_destination(struct wl_client *client, struct wl_resource *resource,
                                         int32_t width, int32_t height);
    static void on_viewport_destroy(struct wl_resource *resource);

    static void frac_scale_mgr_destroy(struct wl_client *client, struct wl_resource *resource);
    static void frac_scale_mgr_get_fractional_scale(struct wl_client *client,
                                                    struct wl_resource *resource, uint32_t id,
                                                    struct wl_resource *surface);
    static void frac_scale_destroy(struct wl_client *client, struct wl_resource *resource);
    static void on_frac_scale_destroy(struct wl_resource *resource);

    OutputSlot outputs_[MAX_OUTPUTS];
    size_t output_count_;
    uint32_t next_output_id_;
    gfx::CursorMode cursor_mode_;

    gfx::Cursor cursor_;
    int32_t ptr_x_;
    int32_t ptr_y_;
    DecorationRenderer decorations_;
    struct gfx_input input_;
    bool input_initialized_;

    struct wl_display *display_;
    struct wl_event_loop *loop_;
    struct wl_global *compositor_global_;
    struct wl_global *seat_global_;
    struct wl_global *xdg_wm_base_global_;
    struct wl_global *decoration_manager_global_;
    struct wl_global *xdg_output_manager_global_;
    struct wl_global *viewporter_global_;
    struct wl_global *fractional_scale_manager_global_;
    struct wl_global *layer_shell_global_;
    struct wl_global *foreign_toplevel_list_global_;
    struct wl_global *brisa_shell_global_;
    struct wl_global *session_lock_manager_global_;
    struct wl_global *workspace_manager_global_;
    struct wl_global *dmabuf_global_;
    ClientCreatedHook client_created_hook_;
    bool client_listener_added_;
    struct wl_list seat_resources_;
    struct wl_list pointer_resources_;
    struct wl_list keyboard_resources_;
    struct wl_list surfaces_;
    struct wl_list layer_surfaces_;
    struct wl_list foreign_list_clients_;
    struct wl_list foreign_handles_;
    struct wl_list shell_clients_;
    struct wl_list lock_surfaces_;
    struct wl_list workspace_clients_;
    struct wl_list workspace_handles_;
    struct wl_list popup_grabs_;
    WorkspaceRecord workspaces_[MAX_WORKSPACES];
    size_t workspace_count_;
    uint32_t active_workspace_id_;
    uint32_t next_workspace_id_;
    SessionLockRecord *active_lock_;
    bool session_locked_;
    bool show_desktop_active_;
    bool super_tap_pending_;
    bool alt_tab_active_;
    uint64_t next_foreign_gen_;

    TrackedFd drm_sources_[MAX_OUTPUTS];
    size_t drm_source_count_;
    TrackedFd hotplug_sources_[MAX_OUTPUTS];
    size_t hotplug_source_count_;
    struct wl_event_source *input_hotplug_source_;
    TrackedFd input_sources_[GFX_INPUT_MAX_DEVS];
    size_t input_source_count_;
    struct wl_event_source *sigint_source_;
    struct wl_event_source *sigterm_source_;
    struct wl_event_source *sigusr1_source_;
    struct wl_event_source *sigusr2_source_;
    struct wl_event_source *timer_source_;
    struct wl_event_source *key_repeat_timer_;
    struct wl_event_source *snap_hover_timer_;
    VtSession vt_session_;

    SurfaceRecord *pointer_focus_;
    SurfaceRecord *keyboard_focus_;
    SurfaceRecord *pre_popup_keyboard_focus_;
    uint32_t pointer_enter_serial_;
    uint32_t last_button_serial_;
    uint32_t last_key_serial_;
    SurfaceRecord *cursor_surface_;
    int32_t cursor_hot_x_;
    int32_t cursor_hot_y_;
    bool cursor_client_controlled_;

    WindowGrab grab_;
    SurfaceRecord *hovered_surface_;
    SnapZone drag_snap_zone_;
    gfx::Rect drag_snap_preview_rect_;
    uint32_t snap_hover_surface_id_;
    bool snap_hover_active_;

    uint32_t pressed_buttons_[MAX_PRESSED_BUTTONS];
    size_t pressed_button_count_;
    uint32_t pressed_keys_[MAX_PRESSED_KEYS];
    size_t pressed_key_count_;

    bool mod_lshift_;
    bool mod_rshift_;
    bool mod_lctrl_;
    bool mod_rctrl_;
    bool mod_lalt_;
    bool mod_ralt_;
    bool mod_lsuper_;
    bool mod_rsuper_;
    bool mod_caps_;
    bool mod_num_;
    uint32_t mods_depressed_;
    uint32_t mods_locked_;

    int32_t repeat_rate_;
    int32_t repeat_delay_;
    uint32_t repeat_key_;
    bool repeat_active_;
    uint64_t key_repeat_ticks_;

    char runtime_dir_[256];
    char socket_name_[64];
    int ctl_sock_fd_;
    struct wl_event_source *ctl_sock_source_;
    char ctl_sock_path_[256];

    bool initialized_;
    bool running_;
    bool session_active_;
    bool open_evdev_;
    bool disable_ssd_;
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
