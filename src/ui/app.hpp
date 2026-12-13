#ifndef BRISA_UI_APP_HPP
#define BRISA_UI_APP_HPP

#include "base.hpp"
#include "event.hpp"
#include "loop.hpp"

#include <stdint.h>

struct wl_array;
struct wl_buffer;
struct wl_callback;
struct wl_compositor;
struct wl_display;
struct wl_keyboard;
struct wl_output;
struct wl_pointer;
struct wl_registry;
struct wl_seat;
struct wl_shm;
struct wl_shm_pool;
struct wl_surface;
struct xdg_popup;
struct xdg_surface;
struct xdg_toplevel;
struct xdg_wm_base;
struct zxdg_decoration_manager_v1;
struct zxdg_toplevel_decoration_v1;
struct wp_viewporter;
struct wp_viewport;
struct wp_fractional_scale_manager_v1;
struct wp_fractional_scale_v1;
struct zwlr_layer_shell_v1;
struct zwlr_layer_surface_v1;
struct xkb_context;
struct xkb_keymap;
struct xkb_state;

namespace ui {

class App;
class Window;
class Popup;
class LayerSurface;

/* XDG positioner anchor/gravity bit constants matching xdg-shell.xml. */
enum PopupAnchor : uint32_t {
    ANCHOR_NONE = 0,
    ANCHOR_TOP = 1,
    ANCHOR_BOTTOM = 2,
    ANCHOR_LEFT = 3,
    ANCHOR_RIGHT = 4,
    ANCHOR_TOP_LEFT = 5,
    ANCHOR_BOTTOM_LEFT = 6,
    ANCHOR_TOP_RIGHT = 7,
    ANCHOR_BOTTOM_RIGHT = 8,
};

enum PopupConstraint : uint32_t {
    CONSTRAINT_NONE = 0,
    CONSTRAINT_SLIDE_X = 1u << 0,
    CONSTRAINT_SLIDE_Y = 1u << 1,
    CONSTRAINT_FLIP_X = 1u << 2,
    CONSTRAINT_FLIP_Y = 1u << 3,
    CONSTRAINT_RESIZE_X = 1u << 4,
    CONSTRAINT_RESIZE_Y = 1u << 5,
};

struct WindowOptions {
    const char *title = "BrisaOS";
    const char *app_id = "org.brisa.app";
    int32_t width = 640;
    int32_t height = 480;
    int32_t min_width = 0;
    int32_t min_height = 0;
    bool client_side_decorations = false;
    bool transparent = false;
};

struct PopupOptions {
    Window *parent_window = nullptr;
    Popup *parent_popup = nullptr;
    gfx::Rect anchor_rect = {0, 0, 1, 1};
    int32_t width = 160;
    int32_t height = 120;
    uint32_t anchor = ANCHOR_BOTTOM_LEFT;
    uint32_t gravity = ANCHOR_BOTTOM_RIGHT;
    uint32_t constraint_adjustment =
        CONSTRAINT_FLIP_Y | CONSTRAINT_SLIDE_X | CONSTRAINT_SLIDE_Y;
    int32_t offset_x = 0;
    int32_t offset_y = 0;
    bool grab = true;
    bool transparent = true;
};

/* wlr-layer-shell stacking layer, anchor bitmask, and keyboard interactivity modes. */
enum class Layer : uint32_t {
    Background = 0,
    Bottom = 1,
    Top = 2,
    Overlay = 3,
};

enum LayerAnchor : uint32_t {
    LAYER_ANCHOR_NONE = 0,
    LAYER_ANCHOR_TOP = 1,
    LAYER_ANCHOR_BOTTOM = 2,
    LAYER_ANCHOR_LEFT = 4,
    LAYER_ANCHOR_RIGHT = 8,
};

enum class LayerKeyboard : uint32_t {
    None = 0,
    Exclusive = 1,
    OnDemand = 2,
};

struct LayerSurfaceOptions {
    Layer layer = Layer::Top;
    uint32_t anchor = LAYER_ANCHOR_NONE;
    int32_t width = 0;
    int32_t height = 0;
    int32_t exclusive_zone = 0;
    int32_t margin_top = 0;
    int32_t margin_right = 0;
    int32_t margin_bottom = 0;
    int32_t margin_left = 0;
    LayerKeyboard keyboard = LayerKeyboard::None;
    const char *ns = "brisa-shell";
    bool transparent = true;
    bool bind_output = false;
    size_t output_index = 0;
};

/* Double-buffered wl_shm surface helper with per-buffer damage tracking. */
class ShmSurface {
  public:
    ShmSurface();
    ~ShmSurface();

    ShmSurface(const ShmSurface &) = delete;
    ShmSurface &operator=(const ShmSurface &) = delete;

    void reset();
    void invalidate_all();
    void invalidate_rect(gfx::Rect logical_rect);
    bool has_damage() const { return !pending_damage_.empty(); }

    /* Paints damaged regions into a free SHM buffer and attaches/commits to wl_surface. */
    bool commit(struct wl_compositor *compositor, struct wl_shm *shm,
                struct wp_viewporter *viewporter, struct wl_surface *surface,
                struct wp_viewport **viewport_io, int32_t logical_w, int32_t logical_h,
                uint32_t scale_120, bool transparent,
                const Callback<void(gfx::Canvas &, gfx::Rect, uint32_t)> &paint_cb,
                struct wl_callback **frame_cb_out, const void *frame_listener, void *frame_data);

    void on_buffer_released(struct wl_buffer *buf);

  private:
    struct Slot {
        struct wl_shm_pool *pool;
        struct wl_buffer *buffer;
        int fd;
        uint32_t *pixels;
        size_t byte_size;
        int32_t phys_w;
        int32_t phys_h;
        bool transparent;
        bool busy;
        DamageTracker stale_damage;
    };

    void destroy_slot(Slot &s);
    bool ensure_slot(Slot &s, struct wl_shm *shm, int32_t phys_w, int32_t phys_h, bool transparent);

    Slot slots_[2];
    DamageTracker pending_damage_;
    int32_t last_logical_w_;
    int32_t last_logical_h_;
    uint32_t last_scale_120_;
};

/* Top-level Wayland application window (xdg_toplevel + SSD/CSD + HiDPI + damage tracking). */
class Window {
  public:
    ~Window();

    Window(const Window &) = delete;
    Window &operator=(const Window &) = delete;

    App *app() const { return app_; }
    int32_t width() const { return width_; }
    int32_t height() const { return height_; }
    int32_t phys_width() const { return scale_to_phys(width_, scale_120_); }
    int32_t phys_height() const { return scale_to_phys(height_, scale_120_); }
    uint32_t scale_120() const { return scale_120_; }

    bool configured() const { return configured_; }
    bool activated() const { return activated_; }
    bool maximized() const { return maximized_; }
    bool fullscreen() const { return fullscreen_; }
    bool resizing() const { return resizing_; }
    bool server_side_decorations() const { return ssd_; }
    bool has_auto_csd() const { return wants_ssd_ && !ssd_ && !fullscreen_; }
    int32_t csd_top_inset() const { return has_auto_csd() ? 32 : 0; }
    bool closed() const { return closed_; }
    uint64_t frames_committed() const { return frames_committed_; }

    void set_title(const char *title);
    void set_app_id(const char *app_id);
    void set_min_size(int32_t w, int32_t h);
    void set_max_size(int32_t w, int32_t h);
    void set_maximized(bool maximized);
    void set_fullscreen(bool fullscreen);
    void set_minimized();
    void start_interactive_move(uint32_t serial);
    void start_interactive_resize(uint32_t serial, uint32_t edges);

    /* Marks the full window or a logical rectangle as needing repaint. */
    void invalidate();
    void invalidate_rect(gfx::Rect logical_rect);

    /* Paints and commits if configured, damaged, and not throttled by a pending frame callback. */
    void present_if_needed();

    /* Callbacks invoked on the EventLoop thread. */
    Callback<void(gfx::Canvas &, gfx::Rect dirty_phys, uint32_t scale_120)> on_paint;
    Callback<void(const PointerEvent &)> on_pointer;
    Callback<void(const WheelEvent &)> on_wheel;
    Callback<void(const KeyEvent &)> on_key;
    Callback<void(const ResizeEvent &)> on_resize;
    Callback<void(bool focused)> on_focus;
    /* Optional veto callback invoked before closing; returning false keeps the window open. */
    Callback<bool()> on_close_request;
    Callback<void()> on_close;
    Callback<void()> on_frame;

  private:
    friend class App;
    friend class Popup;

    Window(App *app, const WindowOptions &opts);
    bool create_wayland_objects(const WindowOptions &opts);
    void destroy_wayland_objects();
    void handle_xdg_configure(uint32_t serial);
    void handle_toplevel_configure(int32_t w, int32_t h, bool active, bool maxd, bool full,
                                   bool resz);
    void handle_toplevel_close();
    void handle_deco_configure(uint32_t mode);
    void handle_preferred_scale(uint32_t scale_120);
    void handle_frame_done();
    void handle_pointer(const PointerEvent &ev);
    void handle_wheel(const WheelEvent &ev);
    void paint_csd_titlebar(gfx::Canvas &canvas, uint32_t scale_120);
    void paint_csd_border(gfx::Canvas &canvas, uint32_t scale_120);
    void invalidate_chrome();
    void sync_size_limits();
    uint8_t hit_test_csd_button(int32_t x, int32_t y) const;
    uint32_t hit_test_csd_resize(int32_t x, int32_t y) const;

    static void cb_xdg_configure(void *data, struct xdg_surface *xs, uint32_t serial);
    static void cb_toplevel_configure(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h,
                                      struct wl_array *states);
    static void cb_toplevel_close(void *data, struct xdg_toplevel *tl);
    static void cb_deco_configure(void *data, struct zxdg_toplevel_decoration_v1 *deco,
                                  uint32_t mode);
    static void cb_frac_scale(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale);
    static void cb_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms);

    App *app_;
    struct wl_surface *surface_;
    struct xdg_surface *xdg_surface_;
    struct xdg_toplevel *xdg_toplevel_;
    struct zxdg_toplevel_decoration_v1 *xdg_deco_;
    struct wp_viewport *viewport_;
    struct wp_fractional_scale_v1 *frac_scale_;
    struct wl_callback *frame_cb_;
    ShmSurface shm_;

    int32_t width_;
    int32_t height_;
    int32_t pending_w_;
    int32_t pending_h_;
    int32_t min_width_;
    int32_t min_height_;
    int32_t max_width_;
    int32_t max_height_;
    uint32_t scale_120_;
    String title_;
    bool transparent_;
    bool wants_ssd_;
    bool configured_;
    bool activated_;
    bool maximized_;
    bool fullscreen_;
    bool resizing_;
    bool pending_activated_;
    bool pending_maximized_;
    bool pending_fullscreen_;
    bool pending_resizing_;
    bool ssd_;
    bool closed_;
    bool frame_pending_;
    bool csd_client_entered_;
    uint8_t csd_hover_;
    uint8_t csd_pressed_;
    uint64_t frames_committed_;
};

/* Wayland xdg_popup surface for menus, context menus, dropdowns, and tooltips. */
class Popup {
  public:
    ~Popup();

    Popup(const Popup &) = delete;
    Popup &operator=(const Popup &) = delete;

    App *app() const { return app_; }
    int32_t x() const { return x_; }
    int32_t y() const { return y_; }
    int32_t width() const { return width_; }
    int32_t height() const { return height_; }
    uint32_t scale_120() const { return scale_120_; }
    bool configured() const { return configured_; }
    bool dismissed() const { return dismissed_; }

    void invalidate();
    void invalidate_rect(gfx::Rect logical_rect);
    void present_if_needed();

    Callback<void(gfx::Canvas &, gfx::Rect dirty_phys, uint32_t scale_120)> on_paint;
    Callback<void(const PointerEvent &)> on_pointer;
    Callback<void(const WheelEvent &)> on_wheel;
    Callback<void(const KeyEvent &)> on_key;
    Callback<void()> on_dismiss;

  private:
    friend class App;

    Popup(App *app, const PopupOptions &opts);
    bool create_wayland_objects(const PopupOptions &opts);
    void destroy_wayland_objects();
    void handle_xdg_configure(uint32_t serial);
    void handle_popup_configure(int32_t x, int32_t y, int32_t w, int32_t h);
    void handle_popup_done();
    void handle_preferred_scale(uint32_t scale_120);
    void handle_frame_done();

    static void cb_xdg_configure(void *data, struct xdg_surface *xs, uint32_t serial);
    static void cb_popup_configure(void *data, struct xdg_popup *pop, int32_t x, int32_t y,
                                   int32_t w, int32_t h);
    static void cb_popup_done(void *data, struct xdg_popup *pop);
    static void cb_frac_scale(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale);
    static void cb_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms);

    App *app_;
    struct wl_surface *surface_;
    struct xdg_surface *xdg_surface_;
    struct xdg_popup *xdg_popup_;
    struct wp_viewport *viewport_;
    struct wp_fractional_scale_v1 *frac_scale_;
    struct wl_callback *frame_cb_;
    ShmSurface shm_;

    int32_t x_;
    int32_t y_;
    int32_t width_;
    int32_t height_;
    int32_t pending_x_;
    int32_t pending_y_;
    int32_t pending_w_;
    int32_t pending_h_;
    uint32_t scale_120_;
    bool transparent_;
    bool configured_;
    bool dismissed_;
    bool frame_pending_;
};

/* Desktop shell layer surface (wlr-layer-shell + HiDPI + double-buffered SHM). */
class LayerSurface {
  public:
    ~LayerSurface();

    LayerSurface(const LayerSurface &) = delete;
    LayerSurface &operator=(const LayerSurface &) = delete;

    App *app() const { return app_; }
    struct wl_surface *wl_surface() const { return surface_; }
    struct zwlr_layer_surface_v1 *zwlr_layer_surface() const { return layer_surface_; }
    int32_t width() const { return width_; }
    int32_t height() const { return height_; }
    int32_t phys_width() const { return scale_to_phys(width_, scale_120_); }
    int32_t phys_height() const { return scale_to_phys(height_, scale_120_); }
    uint32_t scale_120() const { return scale_120_; }
    bool configured() const { return configured_; }
    bool closed() const { return closed_; }
    uint64_t frames_committed() const { return frames_committed_; }

    void set_size(int32_t w, int32_t h);
    void set_anchor(uint32_t anchor);
    void set_exclusive_zone(int32_t zone);
    void set_margin(int32_t top, int32_t right, int32_t bottom, int32_t left);
    void set_keyboard(LayerKeyboard mode);
    void set_layer(Layer layer);
    void set_input_passthrough(bool passthrough);
    void commit_config();

    void invalidate();
    void invalidate_rect(gfx::Rect logical_rect);
    void present_if_needed();

    Callback<void(gfx::Canvas &, gfx::Rect dirty_phys, uint32_t scale_120)> on_paint;
    Callback<void(const PointerEvent &)> on_pointer;
    Callback<void(const WheelEvent &)> on_wheel;
    Callback<void(const KeyEvent &)> on_key;
    Callback<void(const ResizeEvent &)> on_resize;
    Callback<void(bool focused)> on_focus;
    Callback<void()> on_closed;
    Callback<void()> on_frame;

  private:
    friend class App;

    LayerSurface(App *app, const LayerSurfaceOptions &opts);
    bool create_wayland_objects(const LayerSurfaceOptions &opts);
    void destroy_wayland_objects();
    void handle_configure(uint32_t serial, uint32_t w, uint32_t h);
    void handle_closed();
    void handle_preferred_scale(uint32_t scale_120);
    void handle_frame_done();

    static void cb_layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
                                   uint32_t w, uint32_t h);
    static void cb_layer_closed(void *data, struct zwlr_layer_surface_v1 *ls);
    static void cb_frac_scale(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale);
    static void cb_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms);

    App *app_;
    struct wl_surface *surface_;
    struct zwlr_layer_surface_v1 *layer_surface_;
    struct wp_viewport *viewport_;
    struct wp_fractional_scale_v1 *frac_scale_;
    struct wl_callback *frame_cb_;
    ShmSurface shm_;

    int32_t width_;
    int32_t height_;
    uint32_t scale_120_;
    bool transparent_;
    bool configured_;
    bool closed_;
    bool frame_pending_;
    uint64_t frames_committed_;
};

/* Application connection owning the EventLoop, Wayland display, XKB state, and windows. */
class App {
  public:
    App();
    ~App();

    App(const App &) = delete;
    App &operator=(const App &) = delete;

    /* Connects to Wayland display (nullptr uses $WAYLAND_DISPLAY / wayland-0) and binds globals. */
    bool connect(const char *socket_name = nullptr);
    void disconnect();
    bool connected() const { return display_ != nullptr && !disconnected_; }

    EventLoop &loop() { return loop_; }
    const EventLoop &loop() const { return loop_; }

    bool roundtrip();
    int run();
    int step(int timeout_ms);
    void quit(int exit_code = 0);

    Window *create_window(const WindowOptions &opts);
    void destroy_window(Window *win);
    Popup *create_popup(const PopupOptions &opts);
    void destroy_popup(Popup *popup);
    LayerSurface *create_layer_surface(const LayerSurfaceOptions &opts);
    void destroy_layer_surface(LayerSurface *ls);
    bool has_layer_shell() const { return layer_shell_ != nullptr; }

    /* Low-level Wayland handles for desktop shell extensions (lock, workspaces, shell protocol). */
    struct wl_display *wl_display() const { return display_; }
    struct wl_compositor *wl_compositor() const { return compositor_; }
    struct wl_shm *wl_shm() const { return shm_; }
    struct wl_seat *wl_seat() const { return seat_; }
    struct wp_viewporter *wp_viewporter() const { return viewporter_; }
    struct wp_fractional_scale_manager_v1 *wp_fractional_scale_manager() const {
        return frac_scale_mgr_;
    }
    struct wl_output *wl_output_at(size_t index) const;
    void flush();

    uint32_t last_input_serial() const { return last_input_serial_; }
    uint32_t modifiers() const { return modifiers_; }
    int32_t repeat_rate() const { return repeat_rate_; }
    int32_t repeat_delay() const { return repeat_delay_; }
    size_t output_count() const { return outputs_.size(); }
    bool has_xkb_keymap() const { return xkb_state_ != nullptr; }

    Callback<void()> on_disconnect;
    Callback<void(struct wl_registry *, uint32_t name, const char *iface, uint32_t version)>
        on_registry_global_ext;
    Callback<void(uint32_t name)> on_registry_remove_ext;
    Callback<void(struct wl_surface *, const PointerEvent &)> on_ext_pointer;
    Callback<void(struct wl_surface *, const WheelEvent &)> on_ext_wheel;
    Callback<void(struct wl_surface *, const KeyEvent &)> on_ext_key;
    Callback<void()> on_before_present;

  private:
    friend class Window;
    friend class Popup;
    friend class LayerSurface;

    struct OutputInfo {
        uint32_t name;
        struct wl_output *output;
        int32_t scale;
    };

    struct SurfaceTarget {
        Window *win;
        Popup *popup;
        LayerSurface *layer;
    };

    SurfaceTarget find_surface_target(struct wl_surface *surf) const;
    void present_all();
    bool on_before_poll(short *out_events);
    void on_after_poll(short revents);
    void handle_disconnect();
    void update_modifier_bits();
    void cancel_key_repeat();
    void arm_key_repeat(uint32_t keycode, uint32_t serial);
    void emit_key_event(KeyEventKind kind, uint32_t keycode, bool repeat, uint32_t serial,
                        uint32_t time_ms);
    bool ensure_default_cursor();
    void destroy_default_cursor();

    /* Static Wayland registry/seat/pointer/keyboard/output/wm_base callbacks. */
    static void on_registry_global(void *data, struct wl_registry *reg, uint32_t name,
                                   const char *iface, uint32_t version);
    static void on_registry_remove(void *data, struct wl_registry *reg, uint32_t name);
    static void on_wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial);
    static void on_seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps);
    static void on_seat_name(void *data, struct wl_seat *seat, const char *name);
    static void on_pointer_enter(void *data, struct wl_pointer *ptr, uint32_t serial,
                                 struct wl_surface *surf, int32_t sx, int32_t sy);
    static void on_pointer_leave(void *data, struct wl_pointer *ptr, uint32_t serial,
                                 struct wl_surface *surf);
    static void on_pointer_motion(void *data, struct wl_pointer *ptr, uint32_t time_ms, int32_t sx,
                                  int32_t sy);
    static void on_pointer_button(void *data, struct wl_pointer *ptr, uint32_t serial,
                                  uint32_t time_ms, uint32_t button, uint32_t state);
    static void on_pointer_axis(void *data, struct wl_pointer *ptr, uint32_t time_ms, uint32_t axis,
                                int32_t value);
    static void on_pointer_frame(void *data, struct wl_pointer *ptr);
    static void on_pointer_axis_source(void *data, struct wl_pointer *ptr, uint32_t source);
    static void on_pointer_axis_stop(void *data, struct wl_pointer *ptr, uint32_t time_ms,
                                     uint32_t axis);
    static void on_pointer_axis_discrete(void *data, struct wl_pointer *ptr, uint32_t axis,
                                         int32_t discrete);
    static void on_keyboard_keymap(void *data, struct wl_keyboard *kbd, uint32_t format, int fd,
                                   uint32_t size);
    static void on_keyboard_enter(void *data, struct wl_keyboard *kbd, uint32_t serial,
                                  struct wl_surface *surf, struct wl_array *keys);
    static void on_keyboard_leave(void *data, struct wl_keyboard *kbd, uint32_t serial,
                                  struct wl_surface *surf);
    static void on_keyboard_key(void *data, struct wl_keyboard *kbd, uint32_t serial,
                                uint32_t time_ms, uint32_t key, uint32_t state);
    static void on_keyboard_modifiers(void *data, struct wl_keyboard *kbd, uint32_t serial,
                                      uint32_t mods_depressed, uint32_t mods_latched,
                                      uint32_t mods_locked, uint32_t group);
    static void on_keyboard_repeat_info(void *data, struct wl_keyboard *kbd, int32_t rate,
                                        int32_t delay);

    EventLoop loop_;
    struct wl_display *display_;
    struct wl_registry *registry_;
    struct wl_compositor *compositor_;
    struct wl_shm *shm_;
    struct wl_seat *seat_;
    struct wl_pointer *pointer_;
    struct wl_keyboard *keyboard_;
    struct xdg_wm_base *wm_base_;
    struct zxdg_decoration_manager_v1 *deco_mgr_;
    struct wp_viewporter *viewporter_;
    struct wp_fractional_scale_manager_v1 *frac_scale_mgr_;
    struct zwlr_layer_shell_v1 *layer_shell_;
    uint32_t compositor_ver_;
    uint32_t seat_ver_;
    bool disconnected_;

    struct xkb_context *xkb_ctx_;
    struct xkb_keymap *xkb_keymap_;
    struct xkb_state *xkb_state_;
    uint32_t modifiers_;
    int32_t repeat_rate_;
    int32_t repeat_delay_;
    uint64_t repeat_timer_id_;
    uint32_t repeat_keycode_;
    uint32_t repeat_serial_;

    struct wl_surface *pointer_focus_;
    struct wl_surface *keyboard_focus_;
    int32_t pointer_x_;
    int32_t pointer_y_;
    uint32_t last_input_serial_;
    uint32_t last_click_time_;
    uint32_t last_click_btn_;
    int32_t last_click_x_;
    int32_t last_click_y_;
    uint8_t click_count_;

    struct wl_surface *cursor_surface_;
    struct wl_shm_pool *cursor_pool_;
    struct wl_buffer *cursor_buffer_;
    int cursor_fd_;
    uint32_t *cursor_pixels_;
    size_t cursor_byte_size_;
    int32_t cursor_hot_x_;
    int32_t cursor_hot_y_;

    Vec<OutputInfo *> outputs_;
    Vec<Window *> windows_;
    Vec<Popup *> popups_;
    Vec<LayerSurface *> layer_surfaces_;
};

} // namespace ui

#endif
