#include "lock_screen.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"

#include <ext-session-lock-v1-client-protocol.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>
#include <viewporter-client-protocol.h>
#include <wayland-client.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

/* ---------------- LockScreenView ---------------- */

LockScreenView::LockScreenView()
    : auth_(nullptr),
      password_box_(nullptr),
      submit_btn_(nullptr),
      mode_(LockMode::Lock),
      selected_user_("brisa"),
      display_name_("BrisaOS User"),
      password_required_(false),
      power_open_(false),
      hovered_hc_(false),
      hovered_power_(false),
      use_24h_(true) {
    set_focusable(true);
    set_accessible_name(ui::tr("lock.title"));
    wallpaper_.use_theme_default(ui::active_theme_mode());
    update_clock(time(nullptr));

    password_box_ = new ui::TextBox(ui::tr("lock.password_placeholder"), false);
    password_box_->set_password(true);
    password_box_->on_submit = [this](const ui::String &) { attempt_authenticate(); };
    add_child(password_box_);

    submit_btn_ = new ui::Button(ui::tr("lock.unlock"), ui::ButtonVariant::Accent);
    submit_btn_->on_click = [this]() { attempt_authenticate(); };
    add_child(submit_btn_);
}

LockScreenView::~LockScreenView() = default;

void LockScreenView::set_auth_backend(const AuthBackend *backend) {
    auth_ = backend;
}

void LockScreenView::configure(LockMode mode, const char *active_user) {
    mode_ = mode;
    error_msg_.clear();
    power_open_ = false;
    password_box_->set_text("");
    password_box_->set_placeholder(ui::tr("lock.password_placeholder"));
    submit_btn_->set_label(ui::tr(mode == LockMode::Login ? "lock.sign_in" : "lock.unlock"));

    selected_user_ = (active_user && active_user[0]) ? active_user : "brisa";
    display_name_ = selected_user_;
    password_required_ = false;

    if (auth_ && auth_->user_count() > 0) {
        const UserAccount *chosen = nullptr;
        for (size_t i = 0; i < auth_->user_count(); i++) {
            const UserAccount *u = auth_->user_at(i);
            if (u && strcmp(u->username.c_str(), selected_user_.c_str()) == 0) {
                chosen = u;
                break;
            }
        }
        if (!chosen) {
            chosen = auth_->user_at(0);
        }
        if (chosen) {
            selected_user_ = chosen->username;
            display_name_ = chosen->display_name;
            password_required_ = chosen->password_required;
        }
    }
    update_clock(time(nullptr));
    invalidate();
}

void LockScreenView::set_wallpaper_theme(ui::ThemeMode mode) {
    wallpaper_.use_theme_default(mode);
    invalidate();
}

void LockScreenView::set_use_24h(bool use_24h) {
    if (use_24h_ != use_24h) {
        use_24h_ = use_24h;
        update_clock(time(nullptr));
    }
}

void LockScreenView::update_clock(time_t now_epoch) {
    struct tm tm_buf;
    if (localtime_r(&now_epoch, &tm_buf)) {
        char tbuf[32];
        char dbuf[48];
        if (use_24h_) {
            snprintf(tbuf, sizeof(tbuf), "%02d:%02d", tm_buf.tm_hour, tm_buf.tm_min);
        } else {
            int h12 = tm_buf.tm_hour % 12;
            if (h12 == 0) h12 = 12;
            snprintf(tbuf, sizeof(tbuf), "%d:%02d %s", h12, tm_buf.tm_min,
                     tm_buf.tm_hour >= 12 ? "PM" : "AM");
        }
        snprintf(dbuf, sizeof(dbuf), "%04d-%02d-%02d", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1,
                 tm_buf.tm_mday);
        clock_text_ = tbuf;
        date_text_ = dbuf;
    } else {
        clock_text_ = use_24h_ ? "00:00" : "12:00 AM";
        date_text_ = "1970-01-01";
    }
    invalidate();
}

void LockScreenView::focus_password() {
    if (host_ && password_box_) {
        host_->set_focus(password_box_, false);
    }
}

bool LockScreenView::attempt_authenticate() {
    bool ok = true;
    if (auth_) {
        ok = auth_->authenticate(selected_user_.c_str(), password_box_->text().c_str());
    }
    if (ok) {
        error_msg_.clear();
        password_box_->set_text("");
        invalidate();
        if (on_authenticated) {
            on_authenticated(selected_user_);
        }
        return true;
    }
    error_msg_ = ui::tr("lock.invalid_password");
    password_box_->set_text("");
    invalidate();
    return false;
}

gfx::Rect LockScreenView::user_pill_rect(size_t idx) const {
    return gfx::Rect{bounds_.x + 24, bounds_.y + bounds_.h - 56 - static_cast<int32_t>(idx) * 40,
                     170, 34};
}

ui::Size LockScreenView::measure(ui::Size available) {
    measured_size_ = ui::Size{available.w > 0 ? available.w : 800,
                              available.h > 0 ? available.h : 600};
    return measured_size_;
}

void LockScreenView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    int32_t card_w = 340;
    int32_t card_h = 264;
    card_rect_ = gfx::Rect{bounds.x + (bounds.w - card_w) / 2,
                           bounds.y + ui::max(110, (bounds.h - card_h) / 2 + 24), card_w, card_h};

    password_box_->arrange(gfx::Rect{card_rect_.x + 28, card_rect_.y + 132, card_w - 56, 36});
    submit_btn_->arrange(gfx::Rect{card_rect_.x + 28, card_rect_.y + 182, card_w - 56, 36});

    power_btn_rect_ = gfx::Rect{bounds.x + bounds.w - 58, bounds.y + bounds.h - 58, 38, 38};
    hc_btn_rect_ = gfx::Rect{power_btn_rect_.x - 46, power_btn_rect_.y, 38, 38};
    restart_btn_rect_ = gfx::Rect{power_btn_rect_.x - 102, power_btn_rect_.y - 80, 140, 34};
    shutdown_btn_rect_ = gfx::Rect{power_btn_rect_.x - 102, power_btn_rect_.y - 42, 140, 34};
}

void LockScreenView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &th = ui::active_theme();
    const ui::WidgetPalette &pal = ui::active_palette();
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    /* Dimmed wallpaper curtain. */
    if (!hc) {
        wallpaper_.paint(ctx.canvas(), ctx.canvas().clip(), ctx.canvas().width(),
                         ctx.canvas().height());
        ctx.fill_rect(bounds_, gfx::Color::rgba(8, 12, 22, 148));
    } else {
        ctx.fill_rect(bounds_, pal.window_bg);
    }

    /* Large centered clock & date above sign-in card. */
    const gfx::Font *clock_font = ui::fonts().get(ui::FontRole::SemiBold, 44, ctx.scale_120());
    const gfx::Font *sub_font = ui::fonts().get_style(ui::TextStyle::Subtitle, ctx.scale_120());
    const gfx::Font *body_font = ui::fonts().get_style(ui::TextStyle::Body, ctx.scale_120());
    const gfx::Font *cap_font = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    gfx::Color fg_hero = hc ? pal.text_primary : gfx::Color::rgb(248, 250, 255);

    if (clock_font) {
        gfx::TextMetrics m = clock_font->measure_text(clock_text_.c_str());
        int32_t cw = ui::phys_to_logical(m.width, ctx.scale_120());
        ctx.draw_text(*clock_font, bounds_.x + (bounds_.w - cw) / 2,
                      ui::max(bounds_.y + 20, card_rect_.y - 96), clock_text_.c_str(), fg_hero);
    }
    if (body_font) {
        gfx::TextMetrics m = body_font->measure_text(date_text_.c_str());
        int32_t dw = ui::phys_to_logical(m.width, ctx.scale_120());
        ctx.draw_text(*body_font, bounds_.x + (bounds_.w - dw) / 2,
                      ui::max(bounds_.y + 72, card_rect_.y - 38), date_text_.c_str(), fg_hero);
    }

    /* Frosted sign-in card. */
    gfx::Color card_bg = hc ? pal.surface_bg : gfx::Color::rgba(28, 34, 48, 228);
    gfx::Color card_border = hc ? pal.ctrl_border_strong : gfx::Color::rgba(255, 255, 255, 42);
    ctx.fill_rounded_rect(card_rect_, 12, card_bg);
    ctx.stroke_rounded_rect(card_rect_, 12, 1, card_border);

    /* Circular user avatar + display name. */
    gfx::Rect av{card_rect_.x + (card_rect_.w - 64) / 2, card_rect_.y + 20, 64, 64};
    ctx.fill_rounded_rect(av, 32, pal.accent);
    ui::icons().draw(ctx, "user", av.x + 16, av.y + 16, 32, pal.text_on_accent);

    if (sub_font) {
        gfx::TextMetrics m = sub_font->measure_text(display_name_.c_str());
        int32_t nw = ui::phys_to_logical(m.width, ctx.scale_120());
        ctx.draw_text(*sub_font, card_rect_.x + (card_rect_.w - nw) / 2, card_rect_.y + 94,
                      display_name_.c_str(), fg_hero);
    }

    paint_children(ctx);

    if (!error_msg_.empty() && cap_font) {
        gfx::TextMetrics m = cap_font->measure_text(error_msg_.c_str());
        int32_t ew = ui::phys_to_logical(m.width, ctx.scale_120());
        ctx.draw_text(*cap_font, card_rect_.x + (card_rect_.w - ew) / 2, card_rect_.y + 230,
                      error_msg_.c_str(), gfx::Color::rgb(255, 118, 118));
    } else if (!password_required_ && cap_font) {
        const char *hint = ui::tr("lock.press_enter");
        gfx::TextMetrics m = cap_font->measure_text(hint);
        int32_t hw = ui::phys_to_logical(m.width, ctx.scale_120());
        ctx.draw_text(*cap_font, card_rect_.x + (card_rect_.w - hw) / 2, card_rect_.y + 230, hint,
                      hc ? pal.text_secondary : gfx::Color::rgb(190, 204, 224));
    }

    /* User selector pills in Login mode when multiple accounts exist. */
    if (mode_ == LockMode::Login && auth_ && auth_->user_count() > 1 && cap_font) {
        for (size_t i = 0; i < auth_->user_count(); i++) {
            const UserAccount *u = auth_->user_at(i);
            if (!u) continue;
            gfx::Rect pr = user_pill_rect(i);
            bool sel = (strcmp(u->username.c_str(), selected_user_.c_str()) == 0);
            ctx.fill_rounded_rect(pr, 6, sel ? pal.accent : card_bg);
            ctx.stroke_rounded_rect(pr, 6, 1, sel ? pal.accent : card_border);
            ui::icons().draw(ctx, "user", pr.x + 8, pr.y + 9, 16, fg_hero);
            ctx.draw_text(*cap_font, pr.x + 30, pr.y + 10, u->display_name.c_str(), fg_hero);
        }
    }

    /* Bottom-right High Contrast & Power controls. */
    gfx::Color btn_hov = gfx::Color::rgba(255, 255, 255, 34);
    ctx.fill_rounded_rect(hc_btn_rect_, 8, hovered_hc_ ? btn_hov : card_bg);
    ctx.stroke_rounded_rect(hc_btn_rect_, 8, 1, card_border);
    ui::icons().draw(ctx, "accessibility", hc_btn_rect_.x + 9, hc_btn_rect_.y + 9, 20, fg_hero);

    ctx.fill_rounded_rect(power_btn_rect_, 8, (hovered_power_ || power_open_) ? btn_hov : card_bg);
    ctx.stroke_rounded_rect(power_btn_rect_, 8, 1, card_border);
    ui::icons().draw(ctx, "power", power_btn_rect_.x + 9, power_btn_rect_.y + 9, 20, fg_hero);

    if (power_open_ && body_font) {
        ctx.fill_rounded_rect(restart_btn_rect_, 6, card_bg);
        ctx.stroke_rounded_rect(restart_btn_rect_, 6, 1, card_border);
        ui::icons().draw(ctx, "undo", restart_btn_rect_.x + 10, restart_btn_rect_.y + 9, 16,
                         fg_hero);
        ctx.draw_text(*body_font, restart_btn_rect_.x + 34, restart_btn_rect_.y + 8,
                      ui::tr("start.power.restart"), fg_hero);

        ctx.fill_rounded_rect(shutdown_btn_rect_, 6, card_bg);
        ctx.stroke_rounded_rect(shutdown_btn_rect_, 6, 1, card_border);
        ui::icons().draw(ctx, "power", shutdown_btn_rect_.x + 10, shutdown_btn_rect_.y + 9, 16,
                         fg_hero);
        ctx.draw_text(*body_font, shutdown_btn_rect_.x + 34, shutdown_btn_rect_.y + 8,
                      ui::tr("start.power.shutdown"), fg_hero);
    }
}

bool LockScreenView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        bool hh = rect_contains(hc_btn_rect_, ev.x, ev.y);
        bool hp = rect_contains(power_btn_rect_, ev.x, ev.y);
        if (hh != hovered_hc_ || hp != hovered_power_) {
            hovered_hc_ = hh;
            hovered_power_ = hp;
            invalidate();
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        if (power_open_) {
            if (rect_contains(restart_btn_rect_, ev.x, ev.y)) {
                power_open_ = false;
                if (on_power_action) on_power_action(PowerAction::Restart);
                return true;
            }
            if (rect_contains(shutdown_btn_rect_, ev.x, ev.y)) {
                power_open_ = false;
                if (on_power_action) on_power_action(PowerAction::ShutDown);
                return true;
            }
            power_open_ = false;
            invalidate();
            return true;
        }
        if (rect_contains(hc_btn_rect_, ev.x, ev.y)) {
            if (on_request_theme) {
                ui::ThemeMode cur = ui::active_theme_mode();
                on_request_theme(cur == ui::ThemeMode::HighContrast ? ui::ThemeMode::Light
                                                                    : ui::ThemeMode::HighContrast);
            }
            return true;
        }
        if (rect_contains(power_btn_rect_, ev.x, ev.y)) {
            power_open_ = !power_open_;
            invalidate();
            return true;
        }
        if (mode_ == LockMode::Login && auth_ && auth_->user_count() > 1) {
            for (size_t i = 0; i < auth_->user_count(); i++) {
                if (rect_contains(user_pill_rect(i), ev.x, ev.y)) {
                    const UserAccount *u = auth_->user_at(i);
                    if (u) {
                        configure(LockMode::Login, u->username.c_str());
                        focus_password();
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

bool LockScreenView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind == ui::KeyEventKind::Down &&
        (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER)) {
        return attempt_authenticate();
    }
    return false;
}

void LockScreenView::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_hc_ = false;
        hovered_power_ = false;
        invalidate();
    }
}

/* ---------------- SessionLockClient ---------------- */

SessionLockClient::SessionLockClient()
    : app_(nullptr),
      manager_(nullptr),
      lock_(nullptr),
      lock_surface_(nullptr),
      surface_(nullptr),
      viewport_(nullptr),
      frame_cb_(nullptr),
      view_(nullptr),
      width_(800),
      height_(600),
      scale_120_(120u),
      locked_(false),
      configured_(false),
      frame_pending_(false),
      mode_(LockMode::Lock) {
    view_ = new LockScreenView();
    host_.set_root(view_, true);
    view_->on_authenticated = [this](const ui::String &user) {
        ui::String u = user;
        unlock_and_destroy();
        if (on_unlocked) {
            on_unlocked(u);
        }
    };
    view_->on_power_action = [this](PowerAction act) {
        if (on_power_action) on_power_action(act);
    };
    view_->on_request_theme = [this](ui::ThemeMode m) {
        if (on_request_theme) on_request_theme(m);
    };
}

SessionLockClient::~SessionLockClient() {
    reset();
}

void SessionLockClient::bind_global(struct wl_registry *reg, uint32_t name, const char *iface,
                                    uint32_t version) {
    if (!reg || !iface) return;
    if (strcmp(iface, ext_session_lock_manager_v1_interface.name) == 0 && !manager_) {
        uint32_t v = version < 1u ? version : 1u;
        manager_ = static_cast<struct ext_session_lock_manager_v1 *>(
            wl_registry_bind(reg, name, &ext_session_lock_manager_v1_interface, v));
    }
}

bool SessionLockClient::lock(ui::App &app, const AuthBackend &auth, LockMode mode,
                             const char *active_user) {
    if (!manager_ || locked_ || !app.wl_compositor() || !app.wl_shm()) {
        return false;
    }
    struct wl_output *out = app.wl_output_at(0);
    if (!out) {
        return false;
    }
    app_ = &app;
    mode_ = mode;
    view_->set_auth_backend(&auth);
    view_->set_wallpaper_theme(ui::active_theme_mode());
    view_->configure(mode, active_user);

    lock_ = ext_session_lock_manager_v1_lock(manager_);
    if (!lock_) {
        return false;
    }
    static struct ext_session_lock_v1_listener lock_listener;
    lock_listener.locked = &SessionLockClient::cb_lock_locked;
    lock_listener.finished = &SessionLockClient::cb_lock_finished;
    ext_session_lock_v1_add_listener(lock_, &lock_listener, this);

    surface_ = wl_compositor_create_surface(app.wl_compositor());
    if (!surface_) {
        cleanup_lock_objects(false);
        return false;
    }
    lock_surface_ = ext_session_lock_v1_get_lock_surface(lock_, surface_, out);
    if (!lock_surface_) {
        cleanup_lock_objects(false);
        return false;
    }
    static struct ext_session_lock_surface_v1_listener ls_listener;
    ls_listener.configure = &SessionLockClient::cb_surface_configure;
    ext_session_lock_surface_v1_add_listener(lock_surface_, &ls_listener, this);

    locked_ = true;
    configured_ = false;
    frame_pending_ = false;
    app.flush();
    return true;
}

void SessionLockClient::cleanup_lock_objects(bool send_unlock) {
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    shm_.reset();
    if (viewport_) {
        wp_viewport_destroy(viewport_);
        viewport_ = nullptr;
    }
    if (lock_surface_) {
        ext_session_lock_surface_v1_destroy(lock_surface_);
        lock_surface_ = nullptr;
    }
    if (surface_) {
        wl_surface_destroy(surface_);
        surface_ = nullptr;
    }
    if (lock_) {
        if (send_unlock) {
            ext_session_lock_v1_unlock_and_destroy(lock_);
        } else {
            ext_session_lock_v1_destroy(lock_);
        }
        lock_ = nullptr;
    }
    locked_ = false;
    configured_ = false;
    frame_pending_ = false;
    if (app_) {
        app_->flush();
    }
}

void SessionLockClient::unlock_and_destroy() {
    if (!locked_ && !lock_) {
        return;
    }
    cleanup_lock_objects(true);
}

void SessionLockClient::reset() {
    cleanup_lock_objects(false);
    if (manager_) {
        ext_session_lock_manager_v1_destroy(manager_);
        manager_ = nullptr;
    }
    app_ = nullptr;
}

void SessionLockClient::handle_pointer(struct wl_surface *surf, const ui::PointerEvent &ev) {
    if (locked_ && surface_ && surf == surface_) {
        host_.dispatch_pointer(ev);
    }
}

void SessionLockClient::handle_wheel(struct wl_surface *surf, const ui::WheelEvent &ev) {
    if (locked_ && surface_ && surf == surface_) {
        host_.dispatch_wheel(ev);
    }
}

void SessionLockClient::handle_key(struct wl_surface *surf, const ui::KeyEvent &ev) {
    if (locked_ && surface_ && surf == surface_) {
        host_.dispatch_key(ev);
    }
}

void SessionLockClient::set_use_24h(bool use_24h) {
    if (view_) {
        view_->set_use_24h(use_24h);
        if (locked_) {
            host_.invalidate_all();
        }
    }
}

void SessionLockClient::update_clock(time_t now_epoch) {
    if (view_) {
        view_->update_clock(now_epoch);
        if (locked_) {
            host_.invalidate_all();
        }
    }
}

void SessionLockClient::on_theme_changed(ui::ThemeMode mode) {
    if (view_) {
        view_->set_wallpaper_theme(mode);
        if (locked_) {
            host_.invalidate_all();
        }
    }
}

void SessionLockClient::present_if_needed() {
    if (!locked_ || !configured_ || !surface_ || !app_ || frame_pending_) {
        return;
    }
    if (host_.layout_dirty()) {
        host_.layout(width_, height_);
    }
    if (host_.damage().empty() && !shm_.has_damage()) {
        return;
    }
    if (!host_.damage().empty()) {
        const ui::DamageTracker &dmg = host_.damage();
        for (size_t i = 0; i < dmg.count(); i++) {
            shm_.invalidate_rect(dmg.rects()[i]);
        }
        host_.clear_damage();
    }

    static struct wl_callback_listener frame_listener;
    frame_listener.done = &SessionLockClient::cb_frame_done;

    bool committed = shm_.commit(
        app_->wl_compositor(), app_->wl_shm(), app_->wp_viewporter(), surface_, &viewport_, width_,
        height_, scale_120_, false,
        [this](gfx::Canvas &canvas, gfx::Rect dirty_phys, uint32_t sc) {
            host_.paint(canvas, dirty_phys, sc);
        },
        &frame_cb_, &frame_listener, this);
    if (committed) {
        frame_pending_ = (frame_cb_ != nullptr);
    }
}

void SessionLockClient::cb_lock_locked(void *data, struct ext_session_lock_v1 *) {
    auto *self = static_cast<SessionLockClient *>(data);
    self->locked_ = true;
}

void SessionLockClient::cb_lock_finished(void *data, struct ext_session_lock_v1 *) {
    auto *self = static_cast<SessionLockClient *>(data);
    self->cleanup_lock_objects(false);
}

void SessionLockClient::cb_surface_configure(void *data, struct ext_session_lock_surface_v1 *ls,
                                             uint32_t serial, uint32_t width, uint32_t height) {
    auto *self = static_cast<SessionLockClient *>(data);
    ext_session_lock_surface_v1_ack_configure(ls, serial);
    self->width_ = static_cast<int32_t>(width > 0 ? width : 800u);
    self->height_ = static_cast<int32_t>(height > 0 ? height : 600u);
    self->configured_ = true;
    self->host_.layout(self->width_, self->height_);
    self->view_->focus_password();
    self->host_.invalidate_all();
    self->shm_.invalidate_all();
    self->present_if_needed();
    if (self->app_) {
        self->app_->flush();
    }
}

void SessionLockClient::cb_frame_done(void *data, struct wl_callback *cb, uint32_t) {
    auto *self = static_cast<SessionLockClient *>(data);
    if (self->frame_cb_ == cb) {
        self->frame_cb_ = nullptr;
    }
    wl_callback_destroy(cb);
    self->frame_pending_ = false;
    self->present_if_needed();
}

} // namespace desktop
