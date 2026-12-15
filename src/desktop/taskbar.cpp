#include "taskbar.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "theme.hpp"

#include <linux/input-event-codes.h>
#include <stdio.h>
#include <string.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

bool str_eq_ci(const char *a, const char *b) {
    if (!a || !b) {
        return false;
    }
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? static_cast<char>(*a - 'A' + 'a') : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? static_cast<char>(*b - 'A' + 'a') : *b;
        if (ca != cb) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

const char *guess_icon_for_app(const char *app_id, const char *title) {
    if (app_id && (strstr(app_id, "havoc") || strstr(app_id, "terminal") ||
                   strstr(app_id, "bterm") || strstr(app_id, "sh"))) {
        return "app-terminal";
    }
    if (app_id && strstr(app_id, "gallery")) {
        return "app-gallery";
    }
    if (app_id && (strstr(app_id, "explorer") || strstr(app_id, "files"))) {
        return "app-explorer";
    }
    if (app_id && strstr(app_id, "settings")) {
        return "app-settings";
    }
    if (app_id && (strstr(app_id, "editor") || strstr(app_id, "notepad"))) {
        return "app-editor";
    }
    if (app_id && strstr(app_id, "gfxdemo")) {
        return "app-gfxdemo";
    }
    if (title && (strstr(title, "Terminal") || strstr(title, "havoc"))) {
        return "app-terminal";
    }
    return "apps";
}

} // namespace

/* ---------------- PinStore ---------------- */

bool PinStore::load_file(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        return false;
    }
    ids_.clear();
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' ||
                           line[len - 1] == ' ' || line[len - 1] == '\t')) {
            line[--len] = '\0';
        }
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '#') {
            continue;
        }
        pin(p);
    }
    fclose(f);
    return true;
}

bool PinStore::save_file(const char *path) const {
    if (!path || !path[0]) {
        return false;
    }
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    fprintf(f, "# BrisaOS taskbar pinned apps\n");
    for (size_t i = 0; i < ids_.size(); i++) {
        fprintf(f, "%s\n", ids_[i].c_str());
    }
    fclose(f);
    return true;
}

bool PinStore::is_pinned(const char *id) const {
    if (!id || !id[0]) {
        return false;
    }
    for (size_t i = 0; i < ids_.size(); i++) {
        if (strcmp(ids_[i].c_str(), id) == 0) {
            return true;
        }
    }
    return false;
}

bool PinStore::pin(const char *id) {
    if (!id || !id[0] || is_pinned(id)) {
        return false;
    }
    return ids_.push_back(ui::String(id));
}

bool PinStore::unpin(const char *id) {
    if (!id || !id[0]) {
        return false;
    }
    for (size_t i = 0; i < ids_.size(); i++) {
        if (strcmp(ids_[i].c_str(), id) == 0) {
            ids_.erase(i);
            return true;
        }
    }
    return false;
}

/* ---------------- TaskbarView ---------------- */

TaskbarView::TaskbarView()
    : start_rect_{0, 0, 0, 0}, task_view_rect_{0, 0, 0, 0}, tray_qs_rect_{0, 0, 0, 0},
      tray_bell_rect_{0, 0, 0, 0}, tray_clock_rect_{0, 0, 0, 0}, show_desktop_rect_{0, 0, 0, 0},
      hovered_zone_(HitZone::None), hovered_slot_(-1), kb_index_(-1), start_open_(false),
      show_task_view_btn_(false), task_view_open_(false), qs_open_(false), notif_open_(false),
      unread_notifs_(0), net_online_(true), vol_muted_(false), use_24h_(true), battery_pct_(-1) {
    set_focusable(true);
    set_accessible_name("Taskbar");
    update_clock(time(nullptr));
}

TaskbarView::~TaskbarView() {
    slot_menu_.close();
}

void TaskbarView::set_known_apps(const ui::Vec<TaskbarAppSpec> &apps) {
    specs_.clear();
    for (size_t i = 0; i < apps.size(); i++) {
        specs_.push_back(apps[i]);
    }
    rebuild_slots();
    layout_regions();
    invalidate();
}

void TaskbarView::set_pinned_ids(const ui::Vec<ui::String> &ids) {
    pinned_ids_.clear();
    for (size_t i = 0; i < ids.size(); i++) {
        pinned_ids_.push_back(ids[i]);
    }
    rebuild_slots();
    layout_regions();
    invalidate();
}

bool TaskbarView::is_pinned(const char *app_key) const {
    if (!app_key || !app_key[0]) {
        return false;
    }
    for (size_t i = 0; i < pinned_ids_.size(); i++) {
        if (strcmp(pinned_ids_[i].c_str(), app_key) == 0) {
            return true;
        }
    }
    return false;
}

void TaskbarView::set_pinned(const char *app_key, bool pinned) {
    if (!app_key || !app_key[0]) {
        return;
    }
    bool currently = is_pinned(app_key);
    if (currently == pinned) {
        return;
    }
    if (pinned) {
        pinned_ids_.push_back(ui::String(app_key));
    } else {
        for (size_t i = 0; i < pinned_ids_.size(); i++) {
            if (strcmp(pinned_ids_[i].c_str(), app_key) == 0) {
                pinned_ids_.erase(i);
                break;
            }
        }
    }
    rebuild_slots();
    layout_regions();
    invalidate();
    if (on_pin_changed) {
        on_pin_changed(ui::String(app_key), pinned);
    }
}

void TaskbarView::sync_toplevels(const ui::Vec<ToplevelInfo> &toplevels) {
    toplevels_.clear();
    for (size_t i = 0; i < toplevels.size(); i++) {
        toplevels_.push_back(toplevels[i]);
    }
    rebuild_slots();
    layout_regions();
    invalidate();
}

void TaskbarView::set_start_open(bool open) {
    if (start_open_ != open) {
        start_open_ = open;
        invalidate_rect(start_rect_);
    }
}

void TaskbarView::set_task_view_visible(bool visible) {
    if (show_task_view_btn_ != visible) {
        show_task_view_btn_ = visible;
        layout_regions();
        invalidate();
    }
}

void TaskbarView::set_task_view_open(bool open) {
    if (task_view_open_ != open) {
        task_view_open_ = open;
        invalidate_rect(task_view_rect_);
    }
}

void TaskbarView::set_quick_settings_open(bool open) {
    if (qs_open_ != open) {
        qs_open_ = open;
        invalidate_rect(tray_qs_rect_);
    }
}

void TaskbarView::set_notifications_open(bool open) {
    if (notif_open_ != open) {
        notif_open_ = open;
        invalidate_rect(tray_bell_rect_);
    }
}

void TaskbarView::set_unread_notifications(int32_t count) {
    if (count < 0) count = 0;
    if (unread_notifs_ != count) {
        unread_notifs_ = count;
        invalidate_rect(tray_bell_rect_);
    }
}

void TaskbarView::set_network_online(bool online) {
    if (net_online_ != online) {
        net_online_ = online;
        invalidate_rect(tray_qs_rect_);
    }
}

void TaskbarView::set_volume_muted(bool muted) {
    if (vol_muted_ != muted) {
        vol_muted_ = muted;
        invalidate_rect(tray_qs_rect_);
    }
}

void TaskbarView::set_battery_percent(int32_t pct) {
    if (battery_pct_ != pct) {
        battery_pct_ = pct;
        layout_regions();
        invalidate();
    }
}

void TaskbarView::set_use_24h(bool use_24h) {
    if (use_24h_ != use_24h) {
        use_24h_ = use_24h;
        update_clock(time(nullptr));
        invalidate_rect(tray_clock_rect_);
    }
}

bool TaskbarView::update_clock(time_t now_epoch) {
    struct tm tm_buf;
    if (!localtime_r(&now_epoch, &tm_buf)) {
        return false;
    }
    char tstr[32];
    char dstr[48];
    if (use_24h_) {
        snprintf(tstr, sizeof(tstr), "%02d:%02d", tm_buf.tm_hour, tm_buf.tm_min);
    } else {
        int h12 = tm_buf.tm_hour % 12;
        if (h12 == 0) h12 = 12;
        snprintf(tstr, sizeof(tstr), "%d:%02d %s", h12, tm_buf.tm_min,
                 tm_buf.tm_hour >= 12 ? "PM" : "AM");
    }
    snprintf(dstr, sizeof(dstr), "%04d-%02d-%02d", tm_buf.tm_year + 1900, tm_buf.tm_mon + 1,
             tm_buf.tm_mday);
    bool changed = (strcmp(clock_text_.c_str(), tstr) != 0 || strcmp(date_text_.c_str(), dstr) != 0);
    if (changed) {
        clock_text_ = tstr;
        date_text_ = dstr;
        invalidate_rect(tray_clock_rect_);
    }
    return changed;
}

const TaskbarAppSpec *TaskbarView::find_spec_by_id(const char *id) const {
    if (!id || !id[0]) {
        return nullptr;
    }
    for (size_t i = 0; i < specs_.size(); i++) {
        if (strcmp(specs_[i].id.c_str(), id) == 0) {
            return &specs_[i];
        }
    }
    return nullptr;
}

const TaskbarAppSpec *TaskbarView::find_spec_by_app_id(const char *app_id) const {
    if (!app_id || !app_id[0]) {
        return nullptr;
    }
    for (size_t i = 0; i < specs_.size(); i++) {
        if (str_eq_ci(specs_[i].app_id.c_str(), app_id) ||
            str_eq_ci(specs_[i].id.c_str(), app_id)) {
            return &specs_[i];
        }
    }
    return nullptr;
}

void TaskbarView::rebuild_slots() {
    slots_.clear();

    /* 1. Add all pinned apps first (in pinned order). */
    for (size_t i = 0; i < pinned_ids_.size(); i++) {
        const TaskbarAppSpec *sp = find_spec_by_id(pinned_ids_[i].c_str());
        DockSlot slot;
        slot.app_key = pinned_ids_[i];
        slot.pinned = true;
        if (sp) {
            slot.label = sp->label;
            slot.icon_name = sp->icon_name;
            slot.exec_cmd = sp->exec_cmd;
        } else {
            slot.label = pinned_ids_[i];
            slot.icon_name = guess_icon_for_app(pinned_ids_[i].c_str(), nullptr);
        }
        slots_.push_back(ui::move(slot));
    }

    /* 2. Match running toplevels to pinned slots or append as unpinned running slots. */
    for (size_t i = 0; i < toplevels_.size(); i++) {
        const ToplevelInfo &tl = toplevels_[i];
        const TaskbarAppSpec *sp = find_spec_by_app_id(tl.app_id.c_str());
        const char *key = sp ? sp->id.c_str() : (tl.app_id.empty() ? nullptr : tl.app_id.c_str());

        int32_t match_idx = -1;
        if (key) {
            for (size_t s = 0; s < slots_.size(); s++) {
                if (strcmp(slots_[s].app_key.c_str(), key) == 0) {
                    match_idx = static_cast<int32_t>(s);
                    break;
                }
            }
        }
        if (match_idx >= 0) {
            DockSlot &slot = slots_[static_cast<size_t>(match_idx)];
            slot.running = true;
            if (!slot.active || tl.activated) {
                slot.toplevel_id = tl.id;
                slot.active = tl.activated;
                slot.minimized = tl.minimized;
            }
        } else {
            DockSlot slot;
            if (key) {
                slot.app_key = key;
            } else {
                char kbuf[32];
                snprintf(kbuf, sizeof(kbuf), "win-%u", tl.id);
                slot.app_key = kbuf;
            }
            slot.label = !tl.title.empty() ? tl.title : (sp ? sp->label : slot.app_key);
            slot.icon_name =
                sp ? sp->icon_name : ui::String(guess_icon_for_app(tl.app_id.c_str(), tl.title.c_str()));
            if (sp) {
                slot.exec_cmd = sp->exec_cmd;
            }
            slot.pinned = false;
            slot.running = true;
            slot.active = tl.activated;
            slot.minimized = tl.minimized;
            slot.toplevel_id = tl.id;
            slots_.push_back(ui::move(slot));
        }
    }
}

void TaskbarView::layout_regions() {
    int32_t w = bounds_.w;
    int32_t h = bounds_.h > 0 ? bounds_.h : BAR_HEIGHT;
    int32_t y_btn = bounds_.y + (h - BTN_H) / 2;

    /* Right system tray area (right-to-left). */
    int32_t rx = bounds_.x + w;
    show_desktop_rect_ = gfx::Rect{rx - SHOW_DESKTOP_W, bounds_.y, SHOW_DESKTOP_W, h};
    rx -= SHOW_DESKTOP_W + 4;

    int32_t clock_w = 82;
    tray_clock_rect_ = gfx::Rect{rx - clock_w, y_btn, clock_w, BTN_H};
    rx -= clock_w + 4;

    int32_t bell_w = 34;
    tray_bell_rect_ = gfx::Rect{rx - bell_w, y_btn, bell_w, BTN_H};
    rx -= bell_w + 4;

    int32_t qs_w = (battery_pct_ >= 0) ? 78 : 56;
    tray_qs_rect_ = gfx::Rect{rx - qs_w, y_btn, qs_w, BTN_H};
    int32_t tray_left = tray_qs_rect_.x - 8;

    /* Centered dock: Start + optional Task View + app slots. */
    size_t btn_count = 1 + (show_task_view_btn_ ? 1 : 0) + slots_.size();
    int32_t total_w =
        static_cast<int32_t>(btn_count) * BTN_W + static_cast<int32_t>(btn_count - 1) * BTN_GAP;
    int32_t cx = bounds_.x + (w - total_w) / 2;
    if (cx + total_w > tray_left) {
        cx = tray_left - total_w;
    }
    if (cx < bounds_.x + 8) {
        cx = bounds_.x + 8;
    }

    start_rect_ = gfx::Rect{cx, y_btn, BTN_W, BTN_H};
    cx += BTN_W + BTN_GAP;

    if (show_task_view_btn_) {
        task_view_rect_ = gfx::Rect{cx, y_btn, BTN_W, BTN_H};
        cx += BTN_W + BTN_GAP;
    } else {
        task_view_rect_ = gfx::Rect{0, 0, 0, 0};
    }

    for (size_t i = 0; i < slots_.size(); i++) {
        slots_[i].rect = gfx::Rect{cx, y_btn, BTN_W, BTN_H};
        cx += BTN_W + BTN_GAP;
    }
}

TaskbarView::HitZone TaskbarView::hit_test_zone(int32_t x, int32_t y,
                                                int32_t *out_slot_index) const {
    if (out_slot_index) {
        *out_slot_index = -1;
    }
    if (rect_contains(start_rect_, x, y)) {
        return HitZone::Start;
    }
    if (show_task_view_btn_ && rect_contains(task_view_rect_, x, y)) {
        return HitZone::TaskView;
    }
    for (size_t i = 0; i < slots_.size(); i++) {
        if (rect_contains(slots_[i].rect, x, y)) {
            if (out_slot_index) {
                *out_slot_index = static_cast<int32_t>(i);
            }
            return HitZone::AppSlot;
        }
    }
    if (rect_contains(tray_qs_rect_, x, y)) {
        return HitZone::QuickSettings;
    }
    if (rect_contains(tray_bell_rect_, x, y)) {
        return HitZone::Notifications;
    }
    if (rect_contains(tray_clock_rect_, x, y)) {
        return HitZone::Clock;
    }
    if (rect_contains(show_desktop_rect_, x, y)) {
        return HitZone::ShowDesktop;
    }
    return HitZone::None;
}

ui::Size TaskbarView::measure(ui::Size available) {
    return ui::Size{available.w, BAR_HEIGHT};
}

void TaskbarView::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_regions();
    layout_dirty_ = false;
}

void TaskbarView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &t = ui::active_theme();
    bool dark = (t.mode == ui::ThemeMode::Dark);
    bool hc = (t.mode == ui::ThemeMode::HighContrast);

    /* Taskbar background and subtle 1px top border. */
    gfx::Color bar_bg = hc ? gfx::Color::rgb(0, 0, 0)
                           : (dark ? gfx::Color::rgb(26, 30, 38) : gfx::Color::rgb(236, 242, 250));
    gfx::Color top_line =
        hc ? t.ctrl_border_strong : (dark ? gfx::Color::rgb(46, 52, 64) : gfx::Color::rgb(208, 218, 232));
    ctx.fill_rect(bounds_, bar_bg);
    ctx.fill_rect(gfx::Rect{bounds_.x, bounds_.y, bounds_.w, 1}, top_line);

    auto paint_tile_bg = [&](gfx::Rect r, bool active_state, bool hovered_state, bool focused_kb) {
        if (active_state) {
            gfx::Color fill = hc ? t.ctrl_fill : (dark ? gfx::Color::rgba(255, 255, 255, 30)
                                                       : gfx::Color::rgba(255, 255, 255, 210));
            ctx.fill_rounded_rect(r, t.radius_control + 2, fill);
            ctx.stroke_rounded_rect(r, t.radius_control + 2, 1,
                                    hc ? t.accent : t.ctrl_border);
        } else if (hovered_state) {
            gfx::Color fill = hc ? t.ctrl_hover : (dark ? gfx::Color::rgba(255, 255, 255, 18)
                                                        : gfx::Color::rgba(255, 255, 255, 130));
            ctx.fill_rounded_rect(r, t.radius_control + 2, fill);
        }
        if (focused_kb) {
            ctx.stroke_rounded_rect(r, t.radius_control + 2, 2, t.focus_outer);
        }
    };

    /* Start button (BrisaOS logo) */
    paint_tile_bg(start_rect_, start_open_, hovered_zone_ == HitZone::Start,
                  focused_ && kb_index_ == 0);
    ui::icons().draw(ctx, "brisa-logo", start_rect_.x + 8, start_rect_.y + 8, 24,
                     gfx::Color::rgb(255, 255, 255));

    /* Optional Task View button (10.10) */
    if (show_task_view_btn_) {
        paint_tile_bg(task_view_rect_, task_view_open_, hovered_zone_ == HitZone::TaskView, false);
        ui::icons().draw(ctx, "desktop", task_view_rect_.x + 10, task_view_rect_.y + 10, 20,
                         t.text_primary);
    }

    /* Centered pinned & running app buttons */
    for (size_t i = 0; i < slots_.size(); i++) {
        const DockSlot &slot = slots_[i];
        bool is_hov = (hovered_zone_ == HitZone::AppSlot &&
                       hovered_slot_ == static_cast<int32_t>(i));
        bool is_kb = (focused_ && kb_index_ == static_cast<int32_t>(i) + 1);
        paint_tile_bg(slot.rect, slot.active, is_hov, is_kb);

        gfx::Color ico_color =
            slot.active ? t.accent : (slot.minimized ? t.text_secondary : t.text_primary);
        const char *ico = slot.icon_name.empty() ? "apps" : slot.icon_name.c_str();
        if (ui::icons().is_color_icon(ico)) {
            ui::icons().draw(ctx, ico, slot.rect.x + 8, slot.rect.y + 6, 24,
                             gfx::Color::rgb(255, 255, 255));
        } else {
            ui::icons().draw(ctx, ico, slot.rect.x + 10, slot.rect.y + 8, 20, ico_color);
        }

        /* Windows 11-style running indicator pill at bottom of tile. */
        if (slot.running) {
            int32_t pill_w = slot.active ? 16 : 6;
            int32_t pill_h = 3;
            int32_t px = slot.rect.x + (slot.rect.w - pill_w) / 2;
            int32_t py = slot.rect.y + slot.rect.h - 4;
            gfx::Color pill_c = slot.active ? t.accent : t.text_secondary;
            ctx.fill_rounded_rect(gfx::Rect{px, py, pill_w, pill_h}, 1, pill_c);
        }
    }

    /* Right system tray: Quick Settings cluster */
    paint_tile_bg(tray_qs_rect_, qs_open_, hovered_zone_ == HitZone::QuickSettings, false);
    int32_t qx = tray_qs_rect_.x + 8;
    int32_t qy = tray_qs_rect_.y + (tray_qs_rect_.h - 16) / 2;
    ui::icons().draw(ctx, "network", qx, qy, 16,
                     net_online_ ? t.text_primary : t.text_disabled);
    qx += 22;
    ui::icons().draw(ctx, vol_muted_ ? "volume-mute" : "volume", qx, qy, 16, t.text_primary);
    if (battery_pct_ >= 0) {
        qx += 22;
        ui::icons().draw(ctx, "battery", qx, qy, 16,
                         battery_pct_ <= 15 ? t.danger : t.text_primary);
    }

    /* Notification bell + unread badge */
    paint_tile_bg(tray_bell_rect_, notif_open_, hovered_zone_ == HitZone::Notifications, false);
    ui::icons().draw(ctx, "bell", tray_bell_rect_.x + 9, tray_bell_rect_.y + 12, 16,
                     unread_notifs_ > 0 ? t.accent : t.text_primary);
    if (unread_notifs_ > 0) {
        gfx::Rect dot{tray_bell_rect_.x + tray_bell_rect_.w - 11, tray_bell_rect_.y + 7, 7, 7};
        ctx.fill_rounded_rect(dot, 3, t.accent);
    }

    /* Clock and date */
    paint_tile_bg(tray_clock_rect_, false, hovered_zone_ == HitZone::Clock, false);
    const gfx::Font *f_time = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    const gfx::Font *f_date = ui::fonts().get(ui::FontRole::Regular, 10, ctx.scale_120());
    if (f_time && f_time->valid()) {
        gfx::TextOptions opts;
        opts.max_width = tray_clock_rect_.w - 6;
        opts.align = gfx::TextAlign::Right;
        ctx.draw_text(*f_time, tray_clock_rect_.x + 3, tray_clock_rect_.y + 6,
                      clock_text_.c_str(), t.text_primary, opts);
    }
    if (f_date && f_date->valid()) {
        gfx::TextOptions opts;
        opts.max_width = tray_clock_rect_.w - 6;
        opts.align = gfx::TextAlign::Right;
        ctx.draw_text(*f_date, tray_clock_rect_.x + 3, tray_clock_rect_.y + 22,
                      date_text_.c_str(), t.text_secondary, opts);
    }

    /* Show Desktop sliver on far right edge */
    ctx.fill_rect(gfx::Rect{show_desktop_rect_.x, bounds_.y + 10, 1, bounds_.h - 20}, t.divider);
    if (hovered_zone_ == HitZone::ShowDesktop) {
        ctx.fill_rect(gfx::Rect{show_desktop_rect_.x + 1, bounds_.y + 1,
                                show_desktop_rect_.w - 1, bounds_.h - 1},
                      t.ctrl_hover);
    }
}

void TaskbarView::open_slot_menu(int32_t slot_idx, int32_t x, int32_t y) {
    if (!host_ || slot_idx < 0 || static_cast<size_t>(slot_idx) >= slots_.size()) {
        return;
    }
    DockSlot copy = slots_[static_cast<size_t>(slot_idx)];
    slot_menu_.close();
    slot_menu_.clear_items();

    if (copy.pinned) {
        slot_menu_.add_item(ui::MenuItem::action(ui::tr("taskbar.unpin"), [this, copy]() {
            set_pinned(copy.app_key.c_str(), false);
        }));
    } else if (!copy.app_key.empty()) {
        slot_menu_.add_item(ui::MenuItem::action(ui::tr("taskbar.pin"), [this, copy]() {
            set_pinned(copy.app_key.c_str(), true);
        }));
    }

    if (copy.running && copy.toplevel_id > 0) {
        slot_menu_.add_item(ui::MenuItem::sep());
        if (copy.minimized) {
            slot_menu_.add_item(ui::MenuItem::action(ui::tr("taskbar.restore"), [this, copy]() {
                if (on_activate_window) on_activate_window(copy.toplevel_id);
            }));
        } else {
            slot_menu_.add_item(ui::MenuItem::action(ui::tr("taskbar.minimize"), [this, copy]() {
                if (on_minimize_window) on_minimize_window(copy.toplevel_id);
            }));
        }
        slot_menu_.add_item(ui::MenuItem::action(ui::tr("taskbar.close"), [this, copy]() {
            if (on_close_window) on_close_window(copy.toplevel_id);
        }));
    }

    slot_menu_.show_at(host_, x, y);
}

bool TaskbarView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        int32_t sidx = -1;
        HitZone hz = hit_test_zone(ev.x, ev.y, &sidx);
        if (hz != hovered_zone_ || sidx != hovered_slot_) {
            hovered_zone_ = hz;
            hovered_slot_ = sidx;
            invalidate();
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Leave) {
        if (hovered_zone_ != HitZone::None || hovered_slot_ >= 0) {
            hovered_zone_ = HitZone::None;
            hovered_slot_ = -1;
            invalidate();
        }
        return false;
    }
    if (ev.kind == ui::PointerEventKind::Down) {
        int32_t sidx = -1;
        HitZone hz = hit_test_zone(ev.x, ev.y, &sidx);
        if (ev.button == ui::MouseButton::Right && hz == HitZone::AppSlot && sidx >= 0) {
            open_slot_menu(sidx, ev.x, ev.y);
            return true;
        }
        if (ev.button == ui::MouseButton::Left) {
            switch (hz) {
            case HitZone::Start:
                if (on_start_clicked) on_start_clicked();
                return true;
            case HitZone::TaskView:
                if (on_task_view_clicked) on_task_view_clicked();
                return true;
            case HitZone::AppSlot:
                if (sidx >= 0 && static_cast<size_t>(sidx) < slots_.size()) {
                    const DockSlot &slot = slots_[static_cast<size_t>(sidx)];
                    if (!slot.running) {
                        if (!slot.exec_cmd.empty() && on_launch_app) {
                            on_launch_app(slot.exec_cmd);
                        }
                    } else if (slot.active && !slot.minimized) {
                        if (on_minimize_window) on_minimize_window(slot.toplevel_id);
                    } else {
                        if (on_activate_window) on_activate_window(slot.toplevel_id);
                    }
                }
                return true;
            case HitZone::QuickSettings:
                if (on_quick_settings_clicked) on_quick_settings_clicked();
                return true;
            case HitZone::Notifications:
            case HitZone::Clock:
                if (on_notifications_clicked) on_notifications_clicked();
                return true;
            case HitZone::ShowDesktop:
                if (on_show_desktop_clicked) on_show_desktop_clicked();
                return true;
            default:
                break;
            }
        }
    }
    return false;
}

bool TaskbarView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    int32_t total = 1 + static_cast<int32_t>(slots_.size());
    if (ev.keycode == KEY_RIGHT) {
        kb_index_ = (kb_index_ + 1) % total;
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_LEFT) {
        kb_index_ = (kb_index_ <= 0) ? (total - 1) : (kb_index_ - 1);
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER || ev.keycode == KEY_SPACE) {
        if (kb_index_ == 0) {
            if (on_start_clicked) on_start_clicked();
            return true;
        }
        int32_t sidx = kb_index_ - 1;
        if (sidx >= 0 && static_cast<size_t>(sidx) < slots_.size()) {
            const DockSlot &slot = slots_[static_cast<size_t>(sidx)];
            if (!slot.running && !slot.exec_cmd.empty() && on_launch_app) {
                on_launch_app(slot.exec_cmd);
            } else if (slot.active && !slot.minimized && on_minimize_window) {
                on_minimize_window(slot.toplevel_id);
            } else if (slot.running && on_activate_window) {
                on_activate_window(slot.toplevel_id);
            }
            return true;
        }
    }
    return false;
}

void TaskbarView::on_hover_changed(bool hovered) {
    if (!hovered && (hovered_zone_ != HitZone::None || hovered_slot_ >= 0)) {
        hovered_zone_ = HitZone::None;
        hovered_slot_ = -1;
        invalidate();
    }
}

} // namespace desktop
