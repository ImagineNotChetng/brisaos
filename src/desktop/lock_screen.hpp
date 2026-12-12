#ifndef BRISA_DESKTOP_LOCK_SCREEN_HPP
#define BRISA_DESKTOP_LOCK_SCREEN_HPP

#include "app.hpp"
#include "auth.hpp"
#include "base.hpp"
#include "start_menu.hpp"
#include "theme.hpp"
#include "wallpaper.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stdint.h>
#include <time.h>

struct ext_session_lock_manager_v1;
struct ext_session_lock_v1;
struct ext_session_lock_surface_v1;

namespace desktop {

enum class LockMode : uint8_t {
    Lock = 0,
    Login = 1,
};

/* Full-screen Windows 11-inspired Lock / Login UI widget. */
class LockScreenView : public ui::Widget {
  public:
    LockScreenView();
    ~LockScreenView() override;

    void set_auth_backend(const AuthBackend *backend);
    void configure(LockMode mode, const char *active_user);
    void set_wallpaper_theme(ui::ThemeMode mode);
    void set_use_24h(bool use_24h);
    void update_clock(time_t now_epoch);
    void focus_password();

    /* Submits the current password input against AuthBackend (returns true if unlocked). */
    bool attempt_authenticate();

    const ui::String &selected_user() const { return selected_user_; }
    const ui::String &error_message() const { return error_msg_; }
    LockMode mode() const { return mode_; }
    ui::TextBox *password_box() { return password_box_; }

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(const ui::String &username)> on_authenticated;
    ui::Callback<void(PowerAction)> on_power_action;
    ui::Callback<void(ui::ThemeMode)> on_request_theme;

  private:
    gfx::Rect user_pill_rect(size_t idx) const;

    const AuthBackend *auth_;
    Wallpaper wallpaper_;
    ui::TextBox *password_box_;
    ui::Button *submit_btn_;

    LockMode mode_;
    ui::String selected_user_;
    ui::String display_name_;
    bool password_required_;
    ui::String error_msg_;
    ui::String clock_text_;
    ui::String date_text_;

    gfx::Rect card_rect_;
    gfx::Rect hc_btn_rect_;
    gfx::Rect power_btn_rect_;
    gfx::Rect restart_btn_rect_;
    gfx::Rect shutdown_btn_rect_;
    bool power_open_;
    bool hovered_hc_;
    bool hovered_power_;
    bool use_24h_;
};

/* Wayland ext-session-lock-v1 client hosting LockScreenView across the primary output. */
class SessionLockClient {
  public:
    SessionLockClient();
    ~SessionLockClient();

    SessionLockClient(const SessionLockClient &) = delete;
    SessionLockClient &operator=(const SessionLockClient &) = delete;

    void bind_global(struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version);
    bool available() const { return manager_ != nullptr; }
    bool locked() const { return locked_; }
    LockMode mode() const { return mode_; }
    struct wl_surface *wl_surface() const { return surface_; }

    bool lock(ui::App &app, const AuthBackend &auth, LockMode mode, const char *active_user);
    void unlock_and_destroy();
    void reset();

    /* Called from App extension hooks to deliver input and repaint the lock surface. */
    void handle_pointer(struct wl_surface *surf, const ui::PointerEvent &ev);
    void handle_wheel(struct wl_surface *surf, const ui::WheelEvent &ev);
    void handle_key(struct wl_surface *surf, const ui::KeyEvent &ev);
    void present_if_needed();
    void set_use_24h(bool use_24h);
    void update_clock(time_t now_epoch);
    void on_theme_changed(ui::ThemeMode mode);

    ui::Callback<void(const ui::String &username)> on_unlocked;
    ui::Callback<void(PowerAction)> on_power_action;
    ui::Callback<void(ui::ThemeMode)> on_request_theme;

  private:
    void cleanup_lock_objects(bool send_unlock);

    static void cb_lock_locked(void *data, struct ext_session_lock_v1 *lock);
    static void cb_lock_finished(void *data, struct ext_session_lock_v1 *lock);
    static void cb_surface_configure(void *data, struct ext_session_lock_surface_v1 *ls,
                                     uint32_t serial, uint32_t width, uint32_t height);
    static void cb_frame_done(void *data, struct wl_callback *cb, uint32_t time_ms);

    ui::App *app_;
    struct ext_session_lock_manager_v1 *manager_;
    struct ext_session_lock_v1 *lock_;
    struct ext_session_lock_surface_v1 *lock_surface_;
    struct wl_surface *surface_;
    struct wp_viewport *viewport_;
    struct wl_callback *frame_cb_;
    ui::ShmSurface shm_;
    ui::WidgetHost host_;
    LockScreenView *view_;

    int32_t width_;
    int32_t height_;
    uint32_t scale_120_;
    bool locked_;
    bool configured_;
    bool frame_pending_;
    LockMode mode_;
};

} // namespace desktop

#endif
