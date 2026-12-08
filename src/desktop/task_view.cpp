#include "task_view.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "theme.hpp"

#include <ext-workspace-v1-client-protocol.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

/* ---------------- WorkspaceClient ---------------- */

WorkspaceClient::WorkspaceClient()
    : manager_(nullptr),
      group_(nullptr),
      can_create_(false),
      fallback_id_seq_(1u),
      active_ws_id_(1u) {}

WorkspaceClient::~WorkspaceClient() {
    reset();
}

void WorkspaceClient::bind_global(struct wl_registry *reg, uint32_t name, const char *iface,
                                  uint32_t version) {
    if (!reg || !iface) {
        return;
    }
    if (strcmp(iface, ext_workspace_manager_v1_interface.name) == 0 && !manager_) {
        uint32_t v = version < 1u ? version : 1u;
        manager_ = static_cast<struct ext_workspace_manager_v1 *>(
            wl_registry_bind(reg, name, &ext_workspace_manager_v1_interface, v));
        if (manager_) {
            static struct ext_workspace_manager_v1_listener listener;
            listener.workspace_group = &WorkspaceClient::cb_mgr_workspace_group;
            listener.workspace = &WorkspaceClient::cb_mgr_workspace;
            listener.done = &WorkspaceClient::cb_mgr_done;
            listener.finished = &WorkspaceClient::cb_mgr_finished;
            ext_workspace_manager_v1_add_listener(manager_, &listener, this);
        }
    }
}

void WorkspaceClient::reset() {
    for (size_t i = 0; i < items_.size(); i++) {
        HandleItem *it = items_[i];
        if (!it) continue;
        if (it->handle) {
            ext_workspace_handle_v1_destroy(it->handle);
        }
        delete it;
    }
    items_.clear();
    snapshot_.clear();
    if (group_) {
        ext_workspace_group_handle_v1_destroy(group_);
        group_ = nullptr;
    }
    if (manager_) {
        ext_workspace_manager_v1_destroy(manager_);
        manager_ = nullptr;
    }
    can_create_ = false;
    active_ws_id_ = 1u;
}

WorkspaceClient::HandleItem *WorkspaceClient::find_item(uint32_t workspace_id) {
    for (size_t i = 0; i < items_.size(); i++) {
        if (items_[i] && !items_[i]->removed && items_[i]->id == workspace_id) {
            return items_[i];
        }
    }
    return nullptr;
}

uint32_t WorkspaceClient::next_workspace_id(uint32_t current_id) const {
    if (snapshot_.size() <= 1) {
        return current_id;
    }
    for (size_t i = 0; i < snapshot_.size(); i++) {
        if (snapshot_[i].id == current_id) {
            return snapshot_[(i + 1) % snapshot_.size()].id;
        }
    }
    return snapshot_[0].id;
}

bool WorkspaceClient::activate(uint32_t workspace_id) {
    if (!manager_) {
        return false;
    }
    HandleItem *it = find_item(workspace_id);
    if (!it || !it->handle || !it->can_activate) {
        return false;
    }
    ext_workspace_handle_v1_activate(it->handle);
    ext_workspace_manager_v1_commit(manager_);
    return true;
}

bool WorkspaceClient::create_workspace(const char *name) {
    if (!manager_ || !group_ || !can_create_) {
        return false;
    }
    ext_workspace_group_handle_v1_create_workspace(group_, name ? name : "");
    ext_workspace_manager_v1_commit(manager_);
    return true;
}

bool WorkspaceClient::remove(uint32_t workspace_id) {
    if (!manager_ || snapshot_.size() <= 1) {
        return false;
    }
    HandleItem *it = find_item(workspace_id);
    if (!it || !it->handle || !it->can_remove) {
        return false;
    }
    ext_workspace_handle_v1_remove(it->handle);
    ext_workspace_manager_v1_commit(manager_);
    return true;
}

void WorkspaceClient::rebuild_snapshot() {
    /* Prune removed handles before rebuilding ordered snapshot. */
    size_t out = 0;
    for (size_t i = 0; i < items_.size(); i++) {
        HandleItem *it = items_[i];
        if (!it || it->removed) {
            if (it) {
                if (it->handle) {
                    ext_workspace_handle_v1_destroy(it->handle);
                }
                delete it;
            }
            continue;
        }
        items_[out++] = it;
    }
    while (items_.size() > out) {
        items_.pop_back();
    }

    snapshot_.clear();
    uint32_t found_active = 0;
    for (size_t i = 0; i < items_.size(); i++) {
        HandleItem *it = items_[i];
        WorkspaceInfo info;
        info.id = it->id;
        info.name = it->name.empty() ? ui::String::format("Desktop %u", it->id) : it->name;
        info.coord = it->coord;
        info.active = it->active;
        info.can_activate = it->can_activate;
        info.can_remove = it->can_remove;
        if (info.active) {
            found_active = info.id;
        }
        snapshot_.push_back(ui::move(info));
    }

    /* Insertion sort by 1D coordinate (small N <= 16). */
    for (size_t i = 1; i < snapshot_.size(); i++) {
        WorkspaceInfo key = snapshot_[i];
        size_t j = i;
        while (j > 0 && snapshot_[j - 1].coord > key.coord) {
            snapshot_[j] = snapshot_[j - 1];
            j--;
        }
        snapshot_[j] = ui::move(key);
    }

    if (found_active != 0) {
        active_ws_id_ = found_active;
    } else if (!snapshot_.empty()) {
        active_ws_id_ = snapshot_[0].id;
    } else {
        active_ws_id_ = 1u;
    }
}

void WorkspaceClient::cb_mgr_workspace_group(void *data, struct ext_workspace_manager_v1 *,
                                             struct ext_workspace_group_handle_v1 *group) {
    auto *self = static_cast<WorkspaceClient *>(data);
    if (self->group_) {
        ext_workspace_group_handle_v1_destroy(self->group_);
    }
    self->group_ = group;
    static struct ext_workspace_group_handle_v1_listener listener;
    listener.capabilities = &WorkspaceClient::cb_grp_capabilities;
    listener.output_enter = &WorkspaceClient::cb_grp_output_enter;
    listener.output_leave = &WorkspaceClient::cb_grp_output_leave;
    listener.workspace_enter = &WorkspaceClient::cb_grp_ws_enter;
    listener.workspace_leave = &WorkspaceClient::cb_grp_ws_leave;
    listener.removed = &WorkspaceClient::cb_grp_removed;
    ext_workspace_group_handle_v1_add_listener(group, &listener, self);
}

void WorkspaceClient::cb_mgr_workspace(void *data, struct ext_workspace_manager_v1 *,
                                       struct ext_workspace_handle_v1 *ws) {
    auto *self = static_cast<WorkspaceClient *>(data);
    auto *item = new HandleItem();
    item->owner = self;
    item->handle = ws;
    item->id = self->fallback_id_seq_++;
    item->coord = static_cast<uint32_t>(self->items_.size());
    self->items_.push_back(item);

    static struct ext_workspace_handle_v1_listener listener;
    listener.id = &WorkspaceClient::cb_ws_id;
    listener.name = &WorkspaceClient::cb_ws_name;
    listener.coordinates = &WorkspaceClient::cb_ws_coordinates;
    listener.state = &WorkspaceClient::cb_ws_state;
    listener.capabilities = &WorkspaceClient::cb_ws_capabilities;
    listener.removed = &WorkspaceClient::cb_ws_removed;
    ext_workspace_handle_v1_add_listener(ws, &listener, item);
}

void WorkspaceClient::cb_mgr_done(void *data, struct ext_workspace_manager_v1 *) {
    auto *self = static_cast<WorkspaceClient *>(data);
    self->rebuild_snapshot();
    if (self->on_changed) {
        self->on_changed();
    }
}

void WorkspaceClient::cb_mgr_finished(void *data, struct ext_workspace_manager_v1 *mgr) {
    auto *self = static_cast<WorkspaceClient *>(data);
    if (self->manager_ == mgr) {
        ext_workspace_manager_v1_destroy(mgr);
        self->manager_ = nullptr;
    }
}

void WorkspaceClient::cb_grp_capabilities(void *data, struct ext_workspace_group_handle_v1 *,
                                          uint32_t caps) {
    auto *self = static_cast<WorkspaceClient *>(data);
    self->can_create_ =
        (caps & EXT_WORKSPACE_GROUP_HANDLE_V1_GROUP_CAPABILITIES_CREATE_WORKSPACE) != 0;
}

void WorkspaceClient::cb_grp_output_enter(void *, struct ext_workspace_group_handle_v1 *,
                                          struct wl_output *) {}
void WorkspaceClient::cb_grp_output_leave(void *, struct ext_workspace_group_handle_v1 *,
                                          struct wl_output *) {}
void WorkspaceClient::cb_grp_ws_enter(void *, struct ext_workspace_group_handle_v1 *,
                                      struct ext_workspace_handle_v1 *) {}
void WorkspaceClient::cb_grp_ws_leave(void *, struct ext_workspace_group_handle_v1 *,
                                      struct ext_workspace_handle_v1 *) {}

void WorkspaceClient::cb_grp_removed(void *data, struct ext_workspace_group_handle_v1 *grp) {
    auto *self = static_cast<WorkspaceClient *>(data);
    if (self->group_ == grp) {
        ext_workspace_group_handle_v1_destroy(grp);
        self->group_ = nullptr;
        self->can_create_ = false;
    }
}

void WorkspaceClient::cb_ws_id(void *data, struct ext_workspace_handle_v1 *, const char *id) {
    auto *item = static_cast<HandleItem *>(data);
    if (item && id && id[0]) {
        unsigned long parsed = strtoul(id, nullptr, 10);
        if (parsed > 0) {
            item->id = static_cast<uint32_t>(parsed);
        }
    }
}

void WorkspaceClient::cb_ws_name(void *data, struct ext_workspace_handle_v1 *, const char *name) {
    auto *item = static_cast<HandleItem *>(data);
    if (item) {
        item->name = name ? name : "";
    }
}

void WorkspaceClient::cb_ws_coordinates(void *data, struct ext_workspace_handle_v1 *,
                                        struct wl_array *coords) {
    auto *item = static_cast<HandleItem *>(data);
    if (item && coords && coords->size >= sizeof(uint32_t) && coords->data) {
        item->coord = *static_cast<const uint32_t *>(coords->data);
    }
}

void WorkspaceClient::cb_ws_state(void *data, struct ext_workspace_handle_v1 *, uint32_t state) {
    auto *item = static_cast<HandleItem *>(data);
    if (item) {
        item->active = (state & EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE) != 0;
    }
}

void WorkspaceClient::cb_ws_capabilities(void *data, struct ext_workspace_handle_v1 *,
                                         uint32_t caps) {
    auto *item = static_cast<HandleItem *>(data);
    if (item) {
        item->can_activate = (caps & EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE) != 0;
        item->can_remove = (caps & EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_REMOVE) != 0;
    }
}

void WorkspaceClient::cb_ws_removed(void *data, struct ext_workspace_handle_v1 *) {
    auto *item = static_cast<HandleItem *>(data);
    if (item) {
        item->removed = true;
    }
}

/* ---------------- TaskView ---------------- */

TaskView::TaskView()
    : active_ws_id_(1u),
      active_ws_name_("Desktop 1"),
      hovered_win_(-1),
      hovered_desk_(-1),
      hovered_new_desk_(false) {
    set_focusable(true);
    set_accessible_name(ui::tr("taskview.title"));
}

TaskView::~TaskView() = default;

void TaskView::sync(const ui::Vec<WorkspaceInfo> &workspaces,
                    const ui::Vec<ToplevelInfo> &toplevels, const AppRegistry *registry) {
    desk_cards_.clear();
    active_ws_id_ = 1u;
    active_ws_name_ = "Desktop 1";

    for (size_t i = 0; i < workspaces.size(); i++) {
        DesktopCard dc;
        dc.workspace_id = workspaces[i].id;
        dc.name = workspaces[i].name;
        dc.active = workspaces[i].active;
        dc.window_count = 0;
        if (dc.active) {
            active_ws_id_ = dc.workspace_id;
            active_ws_name_ = dc.name;
        }
        desk_cards_.push_back(ui::move(dc));
    }
    if (desk_cards_.empty()) {
        DesktopCard dc;
        dc.workspace_id = 1u;
        dc.name = "Desktop 1";
        dc.active = true;
        desk_cards_.push_back(ui::move(dc));
    }

    win_cards_.clear();
    for (size_t i = 0; i < toplevels.size(); i++) {
        const ToplevelInfo &tl = toplevels[i];
        uint32_t ws = tl.workspace_id > 0 ? tl.workspace_id : 1u;
        for (size_t d = 0; d < desk_cards_.size(); d++) {
            if (desk_cards_[d].workspace_id == ws) {
                desk_cards_[d].window_count++;
                break;
            }
        }
        if (ws != active_ws_id_) {
            continue;
        }
        WindowCard wc;
        wc.toplevel_id = tl.id;
        wc.title = tl.title.empty() ? (tl.app_id.empty() ? ui::String("Window") : tl.app_id)
                                    : tl.title;
        wc.icon_name = "apps";
        if (registry) {
            const AppDescriptor *desc = registry->find_by_app_id(tl.app_id.c_str());
            if (!desc) {
                desc = registry->find_by_id(tl.app_id.c_str());
            }
            if (desc && !desc->icon_name.empty()) {
                wc.icon_name = desc->icon_name;
            }
        }
        wc.workspace_id = ws;
        wc.minimized = tl.minimized;
        win_cards_.push_back(ui::move(wc));
    }

    hovered_win_ = -1;
    hovered_desk_ = -1;
    hovered_new_desk_ = false;
    layout_cards();
    invalidate();
}

uint32_t TaskView::next_workspace_after(uint32_t ws_id) const {
    if (desk_cards_.size() <= 1) {
        return ws_id;
    }
    for (size_t i = 0; i < desk_cards_.size(); i++) {
        if (desk_cards_[i].workspace_id == ws_id) {
            return desk_cards_[(i + 1) % desk_cards_.size()].workspace_id;
        }
    }
    return desk_cards_[0].workspace_id;
}

void TaskView::layout_cards() {
    int32_t w = bounds_.w > 0 ? bounds_.w : 800;
    int32_t h = bounds_.h > 0 ? bounds_.h : 600;

    strip_rect_ = gfx::Rect{bounds_.x, bounds_.y + h - STRIP_H, w, STRIP_H};

    /* Layout window preview cards in a centered grid above the desktop strip. */
    int32_t gap = 16;
    int32_t max_cols = (w - 48) / (WIN_CARD_W + gap);
    if (max_cols < 1) max_cols = 1;
    if (max_cols > 4) max_cols = 4;

    int32_t top_y = bounds_.y + 68;
    for (size_t i = 0; i < win_cards_.size(); i++) {
        int32_t row = static_cast<int32_t>(i) / max_cols;
        int32_t col = static_cast<int32_t>(i) % max_cols;
        int32_t row_start = row * max_cols;
        int32_t row_items = static_cast<int32_t>(win_cards_.size()) - row_start;
        if (row_items > max_cols) row_items = max_cols;
        int32_t row_w = row_items * WIN_CARD_W + (row_items - 1) * gap;
        int32_t rx = bounds_.x + (w - row_w) / 2 + col * (WIN_CARD_W + gap);
        int32_t ry = top_y + row * (WIN_CARD_H + gap);

        WindowCard &wc = win_cards_[i];
        wc.card_rect = gfx::Rect{rx, ry, WIN_CARD_W, WIN_CARD_H};
        wc.close_rect = gfx::Rect{rx + WIN_CARD_W - 26, ry + 6, 20, 20};
        if (desk_cards_.size() > 1) {
            wc.move_rect = gfx::Rect{rx + WIN_CARD_W - 64, ry + WIN_CARD_H - 28, 56, 20};
        } else {
            wc.move_rect = gfx::Rect{0, 0, 0, 0};
        }
    }

    /* Layout bottom desktop strip cards + "+ New desktop" card. */
    int32_t dgap = 12;
    bool show_new = desk_cards_.size() < 16;
    int32_t total_w = static_cast<int32_t>(desk_cards_.size()) * DESK_CARD_W +
                      (desk_cards_.empty() ? 0 : (static_cast<int32_t>(desk_cards_.size()) - 1) * dgap);
    if (show_new) {
        total_w += (desk_cards_.empty() ? 0 : dgap) + NEW_DESK_W;
    }
    int32_t dx = bounds_.x + ui::max(16, (w - total_w) / 2);
    int32_t dy = strip_rect_.y + (STRIP_H - DESK_CARD_H) / 2;

    for (size_t i = 0; i < desk_cards_.size(); i++) {
        DesktopCard &dc = desk_cards_[i];
        dc.card_rect = gfx::Rect{dx, dy, DESK_CARD_W, DESK_CARD_H};
        if (desk_cards_.size() > 1) {
            dc.close_rect = gfx::Rect{dx + DESK_CARD_W - 24, dy + 6, 18, 18};
        } else {
            dc.close_rect = gfx::Rect{0, 0, 0, 0};
        }
        dx += DESK_CARD_W + dgap;
    }
    if (show_new) {
        new_desk_rect_ = gfx::Rect{dx, dy, NEW_DESK_W, DESK_CARD_H};
    } else {
        new_desk_rect_ = gfx::Rect{0, 0, 0, 0};
    }
}

ui::Size TaskView::measure(ui::Size available) {
    measured_size_ = ui::Size{available.w > 0 ? available.w : 800,
                              available.h > 0 ? available.h : 600};
    return measured_size_;
}

void TaskView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    layout_cards();
}

void TaskView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &th = ui::active_theme();
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    /* Scrim over the desktop. */
    gfx::Color scrim = hc ? th.window_bg : gfx::Color::rgba(14, 18, 28, 188);
    ctx.fill_rect(bounds_, scrim);

    const gfx::Font *sub_font = ui::fonts().get_style(ui::TextStyle::Subtitle, ctx.scale_120());
    const gfx::Font *body_font = ui::fonts().get_style(ui::TextStyle::Body, ctx.scale_120());
    const gfx::Font *cap_font = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    gfx::Color fg = hc ? th.text_primary : gfx::Color::rgb(245, 248, 255);
    gfx::Color fg_muted = hc ? th.text_secondary : gfx::Color::rgb(176, 190, 212);
    gfx::Color card_bg = hc ? th.card_bg : gfx::Color::rgba(32, 38, 52, 236);
    gfx::Color card_hov = hc ? th.ctrl_hover : gfx::Color::rgba(46, 54, 72, 244);
    gfx::Color card_border = hc ? th.ctrl_border_strong : gfx::Color::rgba(255, 255, 255, 38);

    /* Top header. */
    if (sub_font) {
        ui::String hdr = ui::String::format("%s — %s", ui::tr("taskview.title"),
                                            active_ws_name_.c_str());
        ctx.draw_text(*sub_font, bounds_.x + 28, bounds_.y + 20, hdr.c_str(), fg);
    }

    /* Window cards or empty state. */
    if (win_cards_.empty()) {
        if (body_font) {
            const char *empty = ui::tr("taskview.empty");
            gfx::TextMetrics m = body_font->measure_text(empty);
            int32_t ew = ui::phys_to_logical(m.width, ctx.scale_120());
            ctx.draw_text(*body_font, bounds_.x + (bounds_.w - ew) / 2,
                          bounds_.y + (bounds_.h - STRIP_H) / 2, empty, fg_muted);
        }
    } else {
        for (size_t i = 0; i < win_cards_.size(); i++) {
            const WindowCard &wc = win_cards_[i];
            bool hov = (static_cast<int32_t>(i) == hovered_win_);
            ctx.fill_rounded_rect(wc.card_rect, 8, hov ? card_hov : card_bg);
            ctx.stroke_rounded_rect(wc.card_rect, 8, hov ? 2 : 1, hov ? th.accent : card_border);

            ui::icons().draw(ctx, wc.icon_name.c_str(), wc.card_rect.x + 10, wc.card_rect.y + 8, 16,
                             fg);
            if (cap_font) {
                gfx::TextOptions topts;
                topts.max_width = wc.card_rect.w - 60;
                ctx.draw_text(*cap_font, wc.card_rect.x + 32, wc.card_rect.y + 9, wc.title.c_str(),
                              fg, topts);
            }
            ui::icons().draw(ctx, "close", wc.close_rect.x + 3, wc.close_rect.y + 3, 14, fg_muted);

            /* Stylized window thumbnail interior. */
            gfx::Rect body{wc.card_rect.x + 10, wc.card_rect.y + 32, wc.card_rect.w - 20,
                           wc.card_rect.h - 42};
            ctx.fill_rounded_rect(body, 6,
                                  hc ? th.window_bg : gfx::Color::rgba(20, 25, 36, 220));
            ctx.stroke_rounded_rect(body, 6, 1, card_border);

            if (!wc.move_rect.empty() && cap_font) {
                ctx.fill_rounded_rect(wc.move_rect, 4, th.accent);
                ctx.draw_text(*cap_font, wc.move_rect.x + 7, wc.move_rect.y + 3,
                              ui::tr("taskview.move"), th.text_on_accent);
            }
        }
    }

    /* Bottom virtual desktop strip. */
    gfx::Color strip_bg = hc ? th.card_bg : gfx::Color::rgba(20, 24, 34, 242);
    ctx.fill_rect(strip_rect_, strip_bg);
    ctx.fill_rect(gfx::Rect{strip_rect_.x, strip_rect_.y, strip_rect_.w, 1}, card_border);

    for (size_t i = 0; i < desk_cards_.size(); i++) {
        const DesktopCard &dc = desk_cards_[i];
        bool hov = (static_cast<int32_t>(i) == hovered_desk_);
        ctx.fill_rounded_rect(dc.card_rect, 8, hov ? card_hov : card_bg);
        ctx.stroke_rounded_rect(dc.card_rect, 8, dc.active ? 2 : 1,
                                dc.active ? th.accent : card_border);

        if (body_font) {
            gfx::TextOptions topts;
            topts.max_width = dc.card_rect.w - 34;
            ctx.draw_text(*body_font, dc.card_rect.x + 12, dc.card_rect.y + 12, dc.name.c_str(), fg,
                          topts);
        }
        if (cap_font) {
            ui::String sub = (dc.window_count == 0)
                                 ? ui::String(ui::tr("taskview.desktop_empty"))
                                 : ui::String::format("%zu", dc.window_count);
            ctx.draw_text(*cap_font, dc.card_rect.x + 12, dc.card_rect.y + 44, sub.c_str(),
                          fg_muted);
        }
        if (!dc.close_rect.empty()) {
            ui::icons().draw(ctx, "close", dc.close_rect.x + 2, dc.close_rect.y + 2, 14, fg_muted);
        }
    }

    if (!new_desk_rect_.empty()) {
        ctx.fill_rounded_rect(new_desk_rect_, 8, hovered_new_desk_ ? card_hov : card_bg);
        ctx.stroke_rounded_rect(new_desk_rect_, 8, 1,
                                hovered_new_desk_ ? th.accent : card_border);
        ui::icons().draw(ctx, "plus", new_desk_rect_.x + (new_desk_rect_.w - 20) / 2,
                         new_desk_rect_.y + 16, 20, fg);
        if (cap_font) {
            const char *lbl = ui::tr("taskview.new_desktop");
            gfx::TextMetrics m = cap_font->measure_text(lbl);
            int32_t lw = ui::phys_to_logical(m.width, ctx.scale_120());
            ctx.draw_text(*cap_font, new_desk_rect_.x + (new_desk_rect_.w - lw) / 2,
                          new_desk_rect_.y + 44, lbl, fg);
        }
    }
}

bool TaskView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        int32_t hw = -1;
        for (size_t i = 0; i < win_cards_.size(); i++) {
            if (rect_contains(win_cards_[i].card_rect, ev.x, ev.y)) {
                hw = static_cast<int32_t>(i);
                break;
            }
        }
        int32_t hd = -1;
        for (size_t i = 0; i < desk_cards_.size(); i++) {
            if (rect_contains(desk_cards_[i].card_rect, ev.x, ev.y)) {
                hd = static_cast<int32_t>(i);
                break;
            }
        }
        bool hn = rect_contains(new_desk_rect_, ev.x, ev.y);
        if (hw != hovered_win_ || hd != hovered_desk_ || hn != hovered_new_desk_) {
            hovered_win_ = hw;
            hovered_desk_ = hd;
            hovered_new_desk_ = hn;
            invalidate();
        }
        return true;
    }

    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        for (size_t i = 0; i < win_cards_.size(); i++) {
            const WindowCard &wc = win_cards_[i];
            if (rect_contains(wc.close_rect, ev.x, ev.y)) {
                if (on_close_window) on_close_window(wc.toplevel_id);
                return true;
            }
            if (rect_contains(wc.move_rect, ev.x, ev.y)) {
                uint32_t target = next_workspace_after(wc.workspace_id);
                if (target != wc.workspace_id && on_move_window) {
                    on_move_window(wc.toplevel_id, target);
                }
                return true;
            }
            if (rect_contains(wc.card_rect, ev.x, ev.y)) {
                if (on_activate_window) on_activate_window(wc.toplevel_id);
                if (on_request_close) on_request_close();
                return true;
            }
        }
        for (size_t i = 0; i < desk_cards_.size(); i++) {
            const DesktopCard &dc = desk_cards_[i];
            if (!dc.close_rect.empty() && rect_contains(dc.close_rect, ev.x, ev.y)) {
                if (on_remove_workspace) on_remove_workspace(dc.workspace_id);
                return true;
            }
            if (rect_contains(dc.card_rect, ev.x, ev.y)) {
                if (on_activate_workspace) on_activate_workspace(dc.workspace_id);
                return true;
            }
        }
        if (rect_contains(new_desk_rect_, ev.x, ev.y)) {
            if (on_create_workspace) on_create_workspace();
            return true;
        }
        /* Clicking outside cards dismisses Task View. */
        if (on_request_close) {
            on_request_close();
        }
        return true;
    }
    return false;
}

bool TaskView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        if (on_request_close) on_request_close();
        return true;
    }
    if (ev.keycode == KEY_LEFT || ev.keycode == KEY_RIGHT) {
        if (desk_cards_.size() > 1 && on_activate_workspace) {
            size_t cur = 0;
            for (size_t i = 0; i < desk_cards_.size(); i++) {
                if (desk_cards_[i].workspace_id == active_ws_id_) {
                    cur = i;
                    break;
                }
            }
            if (ev.keycode == KEY_LEFT && cur > 0) {
                on_activate_workspace(desk_cards_[cur - 1].workspace_id);
            } else if (ev.keycode == KEY_RIGHT && cur + 1 < desk_cards_.size()) {
                on_activate_workspace(desk_cards_[cur + 1].workspace_id);
            }
        }
        return true;
    }
    return false;
}

void TaskView::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_win_ = -1;
        hovered_desk_ = -1;
        hovered_new_desk_ = false;
        invalidate();
    }
}

} // namespace desktop
