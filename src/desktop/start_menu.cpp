#include "start_menu.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "theme.hpp"

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

namespace desktop {

namespace {

constexpr int32_t POWER_ITEM_COUNT = 4;
constexpr int32_t POWER_ROW_H = 34;
constexpr int32_t POWER_POPUP_W = 168;
constexpr int32_t POWER_POPUP_PAD = 6;

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

char to_lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

int str_cmp_ci(const char *a, const char *b) {
    if (!a) a = "";
    if (!b) b = "";
    while (*a && *b) {
        char ca = to_lower_ascii(*a);
        char cb = to_lower_ascii(*b);
        if (ca != cb) {
            return static_cast<int>(static_cast<unsigned char>(ca)) -
                   static_cast<int>(static_cast<unsigned char>(cb));
        }
        a++;
        b++;
    }
    return static_cast<int>(static_cast<unsigned char>(*a)) -
           static_cast<int>(static_cast<unsigned char>(*b));
}

bool str_contains_ci(const char *haystack, const char *needle) {
    if (!needle || !needle[0]) {
        return true;
    }
    if (!haystack || !haystack[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && to_lower_ascii(p[i]) == to_lower_ascii(needle[i])) {
            i++;
        }
        if (i == nlen) {
            return true;
        }
    }
    return false;
}

bool str_starts_with_ci(const char *s, const char *prefix) {
    if (!prefix || !prefix[0]) {
        return true;
    }
    if (!s) {
        return false;
    }
    while (*prefix) {
        if (!*s || to_lower_ascii(*s) != to_lower_ascii(*prefix)) {
            return false;
        }
        s++;
        prefix++;
    }
    return true;
}

struct PowerMenuRow {
    PowerAction action;
    const char *icon;
    const char *tr_key;
};

constexpr PowerMenuRow POWER_ROWS[POWER_ITEM_COUNT] = {
    {PowerAction::Lock, "lock", "start.power.lock"},
    {PowerAction::Sleep, "moon", "start.power.sleep"},
    {PowerAction::Restart, "undo", "start.power.restart"},
    {PowerAction::ShutDown, "power", "start.power.shutdown"},
};

} // namespace

bool execute_power_action(PowerAction action, const char *sleep_path, pid_t init_pid) {
    switch (action) {
    case PowerAction::Sleep: {
        const char *path = (sleep_path && sleep_path[0]) ? sleep_path : "/sys/power/state";
        int fd = open(path, O_WRONLY);
        if (fd < 0) {
            return false;
        }
        const char *mode = "mem\n";
        ssize_t n = write(fd, mode, 4);
        close(fd);
        return n == 4;
    }
    case PowerAction::Restart:
        if (init_pid <= 0) {
            return false;
        }
        return kill(init_pid, SIGUSR2) == 0;
    case PowerAction::ShutDown:
        if (init_pid <= 0) {
            return false;
        }
        return kill(init_pid, SIGUSR1) == 0;
    case PowerAction::Lock:
    default:
        return true;
    }
}

StartMenuView::StartMenuView()
    : search_box_(nullptr),
      username_("brisa"),
      showing_all_(false),
      power_menu_open_(false),
      scroll_y_(0),
      hovered_item_(-1),
      selected_idx_(0),
      hovered_mode_btn_(false),
      hovered_power_btn_(false),
      hovered_power_item_(-1) {
    set_focusable(true);
    set_accessible_name(ui::tr("taskbar.start"));

    search_box_ = new ui::TextBox(ui::tr("start.search_placeholder"), false);
    search_box_->set_padding(ui::Insets{6, 12, 6, 34});
    search_box_->on_change = [this](const ui::String &) {
        scroll_y_ = 0;
        hovered_item_ = -1;
        selected_idx_ = 0;
        rebuild_visible();
        invalidate();
    };
    search_box_->on_submit = [this](const ui::String &) { launch_selected(); };
    add_child(search_box_);
}

StartMenuView::~StartMenuView() = default;

void StartMenuView::set_apps(const ui::Vec<StartAppEntry> &apps) {
    apps_.clear();
    for (size_t i = 0; i < apps.size(); i++) {
        apps_.push_back(apps[i]);
    }
    rebuild_visible();
    invalidate();
}

void StartMenuView::set_username(const char *name) {
    username_.assign((name && name[0]) ? name : "brisa");
    invalidate();
}

void StartMenuView::set_search_query(const char *query) {
    search_box_->set_text(query ? query : "");
    scroll_y_ = 0;
    hovered_item_ = -1;
    selected_idx_ = 0;
    rebuild_visible();
    invalidate();
}

void StartMenuView::set_showing_all(bool all) {
    if (showing_all_ == all) {
        return;
    }
    showing_all_ = all;
    scroll_y_ = 0;
    hovered_item_ = -1;
    selected_idx_ = 0;
    rebuild_visible();
    invalidate();
}

void StartMenuView::set_power_menu_open(bool open) {
    if (power_menu_open_ == open) {
        return;
    }
    power_menu_open_ = open;
    hovered_power_item_ = -1;
    invalidate();
}

void StartMenuView::reset_state() {
    search_box_->set_placeholder(ui::tr("start.search_placeholder"));
    search_box_->set_text("");
    showing_all_ = false;
    power_menu_open_ = false;
    scroll_y_ = 0;
    hovered_item_ = -1;
    selected_idx_ = 0;
    hovered_mode_btn_ = false;
    hovered_power_btn_ = false;
    hovered_power_item_ = -1;
    rebuild_visible();
    focus_search();
    invalidate();
}

void StartMenuView::focus_search() {
    if (host_ && search_box_) {
        host_->set_focus(search_box_, false);
    }
}

const StartAppEntry *StartMenuView::visible_entry(size_t idx) const {
    if (idx >= visible_indices_.size()) {
        return nullptr;
    }
    size_t ai = visible_indices_[idx];
    return ai < apps_.size() ? &apps_[ai] : nullptr;
}

bool StartMenuView::is_list_mode() const {
    return showing_all_ || !search_box_->text().empty();
}

void StartMenuView::rebuild_visible() {
    visible_indices_.clear();
    const ui::String &q = search_box_->text();
    const char *qs = q.c_str();
    bool has_query = !q.empty();

    if (has_query) {
        for (size_t i = 0; i < apps_.size(); i++) {
            const StartAppEntry &a = apps_[i];
            if (str_contains_ci(a.label.c_str(), qs) || str_contains_ci(a.id.c_str(), qs) ||
                str_contains_ci(a.category.c_str(), qs) ||
                str_contains_ci(a.exec_cmd.c_str(), qs)) {
                visible_indices_.push_back(i);
            }
        }
        /* Rank prefix matches on label first, then alphabetical by label. */
        for (size_t i = 1; i < visible_indices_.size(); i++) {
            size_t key = visible_indices_[i];
            bool key_pref = str_starts_with_ci(apps_[key].label.c_str(), qs);
            size_t j = i;
            while (j > 0) {
                size_t prev = visible_indices_[j - 1];
                bool prev_pref = str_starts_with_ci(apps_[prev].label.c_str(), qs);
                bool better = false;
                if (key_pref != prev_pref) {
                    better = key_pref && !prev_pref;
                } else {
                    better = str_cmp_ci(apps_[key].label.c_str(), apps_[prev].label.c_str()) < 0;
                }
                if (!better) {
                    break;
                }
                visible_indices_[j] = prev;
                j--;
            }
            visible_indices_[j] = key;
        }
    } else if (showing_all_) {
        for (size_t i = 0; i < apps_.size(); i++) {
            visible_indices_.push_back(i);
        }
        for (size_t i = 1; i < visible_indices_.size(); i++) {
            size_t key = visible_indices_[i];
            size_t j = i;
            while (j > 0 && str_cmp_ci(apps_[key].label.c_str(),
                                       apps_[visible_indices_[j - 1]].label.c_str()) < 0) {
                visible_indices_[j] = visible_indices_[j - 1];
                j--;
            }
            visible_indices_[j] = key;
        }
    } else {
        for (size_t i = 0; i < apps_.size(); i++) {
            if (apps_[i].pinned) {
                visible_indices_.push_back(i);
            }
        }
    }

    if (visible_indices_.empty()) {
        selected_idx_ = -1;
    } else if (selected_idx_ < 0 || static_cast<size_t>(selected_idx_) >= visible_indices_.size()) {
        selected_idx_ = 0;
    }
    int32_t max_sy = max_scroll_y();
    if (scroll_y_ > max_sy) {
        scroll_y_ = max_sy;
    }
    if (scroll_y_ < 0) {
        scroll_y_ = 0;
    }
}

int32_t StartMenuView::max_scroll_y() const {
    if (content_rect_.h <= 0 || visible_indices_.empty()) {
        return 0;
    }
    int32_t total_h = 0;
    if (is_list_mode()) {
        total_h = static_cast<int32_t>(visible_indices_.size()) * ROW_H;
    } else {
        int32_t rows = (static_cast<int32_t>(visible_indices_.size()) + GRID_COLS - 1) / GRID_COLS;
        total_h = rows * TILE_H;
    }
    return total_h > content_rect_.h ? (total_h - content_rect_.h) : 0;
}

gfx::Rect StartMenuView::item_rect_at(size_t vis_idx) const {
    if (content_rect_.w <= 0) {
        return gfx::Rect{};
    }
    if (is_list_mode()) {
        int32_t y = content_rect_.y + static_cast<int32_t>(vis_idx) * ROW_H - scroll_y_;
        return gfx::Rect{content_rect_.x, y, content_rect_.w, ROW_H - 2};
    }
    int32_t col = static_cast<int32_t>(vis_idx) % GRID_COLS;
    int32_t row = static_cast<int32_t>(vis_idx) / GRID_COLS;
    int32_t cell_w = content_rect_.w / GRID_COLS;
    int32_t x = content_rect_.x + col * cell_w + 4;
    int32_t y = content_rect_.y + row * TILE_H - scroll_y_ + 2;
    return gfx::Rect{x, y, ui::max(1, cell_w - 8), TILE_H - 6};
}

int32_t StartMenuView::hit_test_item(int32_t x, int32_t y) const {
    if (!rect_contains(content_rect_, x, y)) {
        return -1;
    }
    for (size_t i = 0; i < visible_indices_.size(); i++) {
        if (rect_contains(item_rect_at(i), x, y)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

int32_t StartMenuView::hit_test_power_item(int32_t x, int32_t y) const {
    if (!power_menu_open_ || !rect_contains(power_popup_rect_, x, y)) {
        return -1;
    }
    int32_t rel_y = y - (power_popup_rect_.y + POWER_POPUP_PAD);
    if (rel_y < 0) {
        return -1;
    }
    int32_t idx = rel_y / POWER_ROW_H;
    if (idx >= 0 && idx < POWER_ITEM_COUNT) {
        return idx;
    }
    return -1;
}

void StartMenuView::ensure_selected_visible() {
    if (selected_idx_ < 0 || static_cast<size_t>(selected_idx_) >= visible_indices_.size()) {
        return;
    }
    gfx::Rect r = item_rect_at(static_cast<size_t>(selected_idx_));
    if (r.y < content_rect_.y) {
        scroll_y_ -= (content_rect_.y - r.y);
    } else if (r.y + r.h > content_rect_.y + content_rect_.h) {
        scroll_y_ += (r.y + r.h) - (content_rect_.y + content_rect_.h);
    }
    int32_t max_sy = max_scroll_y();
    if (scroll_y_ < 0) scroll_y_ = 0;
    if (scroll_y_ > max_sy) scroll_y_ = max_sy;
}

bool StartMenuView::launch_selected() {
    if (selected_idx_ < 0 || static_cast<size_t>(selected_idx_) >= visible_indices_.size()) {
        return false;
    }
    const StartAppEntry &app = apps_[visible_indices_[static_cast<size_t>(selected_idx_)]];
    ui::String cmd = app.exec_cmd;
    if (on_launch_app && !cmd.empty()) {
        on_launch_app(cmd);
    }
    if (on_request_close) {
        on_request_close();
    }
    return !cmd.empty();
}

void StartMenuView::open_item_context_menu(size_t vis_idx, int32_t x, int32_t y) {
    if (!host_ || vis_idx >= visible_indices_.size()) {
        return;
    }
    const StartAppEntry &app = apps_[visible_indices_[vis_idx]];
    ui::String app_id = app.id;
    bool cur_pinned = app.pinned;

    item_menu_.close();
    item_menu_.clear_items();
    item_menu_.add_item(ui::MenuItem::action(
        ui::tr(cur_pinned ? "taskbar.unpin" : "taskbar.pin"), [this, app_id, cur_pinned]() {
            if (on_toggle_pin) {
                on_toggle_pin(app_id, !cur_pinned);
            }
        }));
    item_menu_.show_at(host_, x, y);
}

ui::Size StartMenuView::measure(ui::Size available) {
    int32_t w = available.w > 0 ? ui::min(available.w, PANEL_W) : PANEL_W;
    int32_t h = available.h > 0 ? ui::min(available.h, PANEL_H) : PANEL_H;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void StartMenuView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);

    search_row_rect_ =
        gfx::Rect{bounds.x + PAD_X, bounds.y + PAD_TOP, ui::max(1, bounds.w - PAD_X * 2), SEARCH_H};
    search_box_->arrange(search_row_rect_);

    int32_t hdr_y = search_row_rect_.y + search_row_rect_.h + 14;
    mode_btn_rect_ = gfx::Rect{bounds.x + bounds.w - PAD_X - 104, hdr_y + 2, 104, 28};

    int32_t content_top = hdr_y + HEADER_H + 8;
    footer_rect_ = gfx::Rect{bounds.x, bounds.y + bounds.h - FOOTER_H, bounds.w, FOOTER_H};
    content_rect_ = gfx::Rect{bounds.x + PAD_X, content_top, ui::max(1, bounds.w - PAD_X * 2),
                              ui::max(1, footer_rect_.y - content_top - 10)};

    power_btn_rect_ =
        gfx::Rect{footer_rect_.x + footer_rect_.w - PAD_X - 38, footer_rect_.y + 8, 38, 38};

    int32_t pop_h = POWER_ITEM_COUNT * POWER_ROW_H + POWER_POPUP_PAD * 2;
    power_popup_rect_ = gfx::Rect{power_btn_rect_.x + power_btn_rect_.w - POWER_POPUP_W,
                                  footer_rect_.y - pop_h - 6, POWER_POPUP_W, pop_h};
}

void StartMenuView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &th = ui::active_theme();
    const ui::WidgetPalette &pal = ui::active_palette();
    bool dark = (th.mode == ui::ThemeMode::Dark);
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    gfx::Color panel_bg = hc ? pal.window_bg
                             : (dark ? gfx::Color::rgb(32, 36, 46) : gfx::Color::rgb(245, 248, 253));
    gfx::Color panel_border =
        hc ? pal.ctrl_border_strong
           : (dark ? gfx::Color::rgb(64, 72, 86) : gfx::Color::rgb(210, 219, 232));
    gfx::Color footer_bg = hc ? pal.surface_bg
                              : (dark ? gfx::Color::rgb(25, 29, 37) : gfx::Color::rgb(234, 240, 249));
    gfx::Color hover_bg =
        hc ? pal.ctrl_hover
           : (dark ? gfx::Color::rgba(255, 255, 255, 22) : gfx::Color::rgba(0, 0, 0, 12));
    gfx::Color tile_badge_bg =
        hc ? pal.surface_bg
           : (dark ? gfx::Color::rgba(255, 255, 255, 16) : gfx::Color::rgb(255, 255, 255));

    /* Outer Start panel surface with Fluent rounded border. */
    ctx.fill_rounded_rect(bounds_, 10, panel_bg);
    ctx.stroke_rounded_rect(bounds_, 10, 1, panel_border);

    /* Paint child TextBox, then draw magnifying glass icon on its left inset. */
    paint_children(ctx);
    ui::icons().draw(ctx, "search", search_row_rect_.x + 10,
                     search_row_rect_.y + (search_row_rect_.h - 16) / 2, 16, pal.text_secondary);

    /* Section header row ("Pinned" / "All apps" / "Search results"). */
    const gfx::Font *sub_font = ui::fonts().get(ui::FontRole::SemiBold, 14, ctx.scale_120());
    const gfx::Font *body_font = ui::fonts().get_style(ui::TextStyle::Body, ctx.scale_120());
    const gfx::Font *cap_font = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());

    int32_t hdr_y = search_row_rect_.y + search_row_rect_.h + 14;
    const char *sec_title = !search_box_->text().empty()
                                ? ui::tr("start.results")
                                : (showing_all_ ? ui::tr("start.all_apps") : ui::tr("start.pinned"));
    if (sub_font) {
        ctx.draw_text(*sub_font, bounds_.x + PAD_X + 2, hdr_y + 7, sec_title, pal.text_primary);
    }

    /* Mode toggle button ("All apps >" or "< Back") when search is empty. */
    if (search_box_->text().empty()) {
        gfx::Color btn_bg = hovered_mode_btn_ ? hover_bg : pal.ctrl_fill;
        ctx.fill_rounded_rect(mode_btn_rect_, 5, btn_bg);
        ctx.stroke_rounded_rect(mode_btn_rect_, 5, 1, pal.ctrl_border);
        if (cap_font) {
            const char *btn_lbl = showing_all_ ? ui::tr("start.back") : ui::tr("start.all_apps_btn");
            gfx::TextMetrics m = cap_font->measure_text(btn_lbl);
            int32_t lw = ui::phys_to_logical(m.width, ctx.scale_120());
            int32_t lh = ui::phys_to_logical(cap_font->line_height(), ctx.scale_120());
            int32_t tx = mode_btn_rect_.x + (mode_btn_rect_.w - lw) / 2;
            int32_t ty = mode_btn_rect_.y + (mode_btn_rect_.h - lh) / 2;
            ctx.draw_text(*cap_font, tx, ty, btn_lbl, pal.text_primary);
        }
    }

    /* App content area (clipped for scrolling). */
    if (ctx.push_clip(content_rect_)) {
        if (visible_indices_.empty()) {
            if (body_font) {
                const char *empty_msg =
                    !search_box_->text().empty() ? ui::tr("start.no_results") : ui::tr("start.no_pinned");
                gfx::TextMetrics m = body_font->measure_text(empty_msg);
                int32_t mw = ui::phys_to_logical(m.width, ctx.scale_120());
                int32_t tx = content_rect_.x + (content_rect_.w - mw) / 2;
                int32_t ty = content_rect_.y + content_rect_.h / 3;
                ctx.draw_text(*body_font, tx, ty, empty_msg, pal.text_secondary);
            }
        } else if (is_list_mode()) {
            for (size_t i = 0; i < visible_indices_.size(); i++) {
                gfx::Rect r = item_rect_at(i);
                if (r.y + r.h < content_rect_.y || r.y > content_rect_.y + content_rect_.h) {
                    continue;
                }
                const StartAppEntry &app = apps_[visible_indices_[i]];
                bool is_sel = (static_cast<int32_t>(i) == selected_idx_);
                bool is_hov = (static_cast<int32_t>(i) == hovered_item_);
                if (is_sel) {
                    ctx.fill_rounded_rect(r, 6, pal.selection_bg);
                    ctx.fill_rounded_rect(gfx::Rect{r.x + 2, r.y + 9, 3, r.h - 18}, 2, pal.accent);
                } else if (is_hov) {
                    ctx.fill_rounded_rect(r, 6, hover_bg);
                }

                gfx::Rect badge{r.x + 10, r.y + (r.h - 28) / 2, 28, 28};
                const char *iname = app.icon_name.empty() ? "apps" : app.icon_name.c_str();
                if (ui::icons().is_color_icon(iname)) {
                    ui::icons().draw(ctx, iname, badge.x + 1, badge.y + 1, 26,
                                     gfx::Color::rgb(255, 255, 255));
                } else {
                    ctx.fill_rounded_rect(badge, 6, tile_badge_bg);
                    ui::icons().draw(ctx, iname, badge.x + 5, badge.y + 5, 18, pal.accent);
                }

                if (body_font) {
                    int32_t lh = ui::phys_to_logical(body_font->line_height(), ctx.scale_120());
                    ctx.draw_text(*body_font, badge.x + badge.w + 12, r.y + (r.h - lh) / 2,
                                  app.label.c_str(), pal.text_primary);
                }
                if (cap_font && !app.category.empty()) {
                    gfx::TextMetrics cm = cap_font->measure_text(app.category.c_str());
                    int32_t cw = ui::phys_to_logical(cm.width, ctx.scale_120());
                    int32_t ch = ui::phys_to_logical(cap_font->line_height(), ctx.scale_120());
                    ctx.draw_text(*cap_font, r.x + r.w - cw - 12, r.y + (r.h - ch) / 2,
                                  app.category.c_str(), pal.text_secondary);
                }
            }
        } else {
            /* Pinned 4-column tile grid. */
            for (size_t i = 0; i < visible_indices_.size(); i++) {
                gfx::Rect r = item_rect_at(i);
                if (r.y + r.h < content_rect_.y || r.y > content_rect_.y + content_rect_.h) {
                    continue;
                }
                const StartAppEntry &app = apps_[visible_indices_[i]];
                bool is_sel = (static_cast<int32_t>(i) == selected_idx_);
                bool is_hov = (static_cast<int32_t>(i) == hovered_item_);
                if (is_sel) {
                    ctx.fill_rounded_rect(r, 6, pal.selection_bg);
                    ctx.stroke_rounded_rect(r, 6, 1, pal.accent);
                } else if (is_hov) {
                    ctx.fill_rounded_rect(r, 6, hover_bg);
                }

                gfx::Rect badge{r.x + (r.w - 40) / 2, r.y + 10, 40, 40};
                const char *iname = app.icon_name.empty() ? "apps" : app.icon_name.c_str();
                if (ui::icons().is_color_icon(iname)) {
                    ui::icons().draw(ctx, iname, badge.x + 2, badge.y + 2, 36,
                                     gfx::Color::rgb(255, 255, 255));
                } else {
                    ctx.fill_rounded_rect(badge, 8, tile_badge_bg);
                    ctx.stroke_rounded_rect(badge, 8, 1, panel_border);
                    ui::icons().draw(ctx, iname, badge.x + 9, badge.y + 9, 22, pal.accent);
                }

                if (cap_font) {
                    gfx::TextMetrics lm = cap_font->measure_text(app.label.c_str());
                    int32_t lw = ui::phys_to_logical(lm.width, ctx.scale_120());
                    int32_t tx = r.x + (r.w - lw) / 2;
                    if (tx < r.x + 4) tx = r.x + 4;
                    ctx.draw_text(*cap_font, tx, badge.y + badge.h + 7, app.label.c_str(),
                                  pal.text_primary);
                }
            }
        }
        ctx.pop_clip();
    }

    /* Footer bar with user badge on left and Power button on right. */
    ctx.fill_rect(gfx::Rect{footer_rect_.x + 1, footer_rect_.y, footer_rect_.w - 2,
                            footer_rect_.h - 1},
                  footer_bg);
    ctx.fill_rect(gfx::Rect{footer_rect_.x + 1, footer_rect_.y, footer_rect_.w - 2, 1},
                  panel_border);

    gfx::Rect avatar{footer_rect_.x + PAD_X, footer_rect_.y + 11, 32, 32};
    ctx.fill_rounded_rect(avatar, 16, pal.accent);
    ui::icons().draw(ctx, "user", avatar.x + 7, avatar.y + 7, 18, pal.text_on_accent);
    if (body_font) {
        int32_t lh = ui::phys_to_logical(body_font->line_height(), ctx.scale_120());
        ctx.draw_text(*body_font, avatar.x + avatar.w + 10,
                      footer_rect_.y + (footer_rect_.h - lh) / 2, username_.c_str(),
                      pal.text_primary);
    }

    if (power_menu_open_ || hovered_power_btn_) {
        ctx.fill_rounded_rect(power_btn_rect_, 6, hover_bg);
    }
    ui::icons().draw(ctx, "power", power_btn_rect_.x + 9, power_btn_rect_.y + 9, 20,
                     pal.text_primary);

    /* Inline floating Power popover anchored above Power button. */
    if (power_menu_open_) {
        ctx.fill_rounded_rect(power_popup_rect_, 8, pal.flyout_bg);
        ctx.stroke_rounded_rect(power_popup_rect_, 8, 1, panel_border);
        for (int32_t i = 0; i < POWER_ITEM_COUNT; i++) {
            gfx::Rect row{power_popup_rect_.x + POWER_POPUP_PAD,
                          power_popup_rect_.y + POWER_POPUP_PAD + i * POWER_ROW_H,
                          power_popup_rect_.w - POWER_POPUP_PAD * 2, POWER_ROW_H - 2};
            if (i == hovered_power_item_) {
                ctx.fill_rounded_rect(row, 5, hover_bg);
            }
            ui::icons().draw(ctx, POWER_ROWS[i].icon, row.x + 10, row.y + (row.h - 16) / 2, 16,
                             pal.text_primary);
            if (body_font) {
                int32_t lh = ui::phys_to_logical(body_font->line_height(), ctx.scale_120());
                ctx.draw_text(*body_font, row.x + 34, row.y + (row.h - lh) / 2,
                              ui::tr(POWER_ROWS[i].tr_key), pal.text_primary);
            }
        }
    }
}

bool StartMenuView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        int32_t prev_item = hovered_item_;
        bool prev_mode = hovered_mode_btn_;
        bool prev_pwr = hovered_power_btn_;
        int32_t prev_pitem = hovered_power_item_;

        if (power_menu_open_) {
            hovered_power_item_ = hit_test_power_item(ev.x, ev.y);
            hovered_item_ = -1;
            hovered_mode_btn_ = false;
            hovered_power_btn_ = rect_contains(power_btn_rect_, ev.x, ev.y);
        } else {
            hovered_power_item_ = -1;
            hovered_mode_btn_ =
                search_box_->text().empty() && rect_contains(mode_btn_rect_, ev.x, ev.y);
            hovered_power_btn_ = rect_contains(power_btn_rect_, ev.x, ev.y);
            hovered_item_ = hit_test_item(ev.x, ev.y);
        }

        if (hovered_item_ != prev_item || hovered_mode_btn_ != prev_mode ||
            hovered_power_btn_ != prev_pwr || hovered_power_item_ != prev_pitem) {
            invalidate();
        }
        return true;
    }

    if (ev.kind == ui::PointerEventKind::Down) {
        if (power_menu_open_) {
            int32_t pi = hit_test_power_item(ev.x, ev.y);
            if (pi >= 0 && pi < POWER_ITEM_COUNT && ev.button == ui::MouseButton::Left) {
                PowerAction act = POWER_ROWS[pi].action;
                power_menu_open_ = false;
                invalidate();
                if (on_request_close) {
                    on_request_close();
                }
                if (on_power_action) {
                    on_power_action(act);
                }
                return true;
            }
            if (rect_contains(power_btn_rect_, ev.x, ev.y) && ev.button == ui::MouseButton::Left) {
                set_power_menu_open(false);
                return true;
            }
            /* Click outside power popover dismisses popover first. */
            set_power_menu_open(false);
            return true;
        }

        if (ev.button == ui::MouseButton::Left) {
            if (search_box_->text().empty() && rect_contains(mode_btn_rect_, ev.x, ev.y)) {
                set_showing_all(!showing_all_);
                return true;
            }
            if (rect_contains(power_btn_rect_, ev.x, ev.y)) {
                set_power_menu_open(true);
                return true;
            }
            int32_t idx = hit_test_item(ev.x, ev.y);
            if (idx >= 0) {
                selected_idx_ = idx;
                launch_selected();
                return true;
            }
        } else if (ev.button == ui::MouseButton::Right) {
            int32_t idx = hit_test_item(ev.x, ev.y);
            if (idx >= 0) {
                selected_idx_ = idx;
                open_item_context_menu(static_cast<size_t>(idx), ev.x, ev.y);
                return true;
            }
        }
    }
    return false;
}

bool StartMenuView::on_wheel(const ui::WheelEvent &ev) {
    int32_t max_sy = max_scroll_y();
    if (max_sy <= 0) {
        return false;
    }
    int32_t next = scroll_y_ + ev.dy * 24;
    if (next < 0) next = 0;
    if (next > max_sy) next = max_sy;
    if (next != scroll_y_) {
        scroll_y_ = next;
        invalidate();
    }
    return true;
}

bool StartMenuView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        if (power_menu_open_) {
            set_power_menu_open(false);
            return true;
        }
        if (!search_box_->text().empty()) {
            set_search_query("");
            return true;
        }
        if (on_request_close) {
            on_request_close();
        }
        return true;
    }

    int32_t count = static_cast<int32_t>(visible_indices_.size());
    if (count > 0) {
        if (ev.keycode == KEY_DOWN) {
            int32_t step = is_list_mode() ? 1 : GRID_COLS;
            selected_idx_ = (selected_idx_ < 0) ? 0 : ui::min(count - 1, selected_idx_ + step);
            ensure_selected_visible();
            invalidate();
            return true;
        }
        if (ev.keycode == KEY_UP) {
            int32_t step = is_list_mode() ? 1 : GRID_COLS;
            selected_idx_ = (selected_idx_ < 0) ? 0 : ui::max(0, selected_idx_ - step);
            ensure_selected_visible();
            invalidate();
            return true;
        }
        if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
            return launch_selected();
        }
    }
    return false;
}

void StartMenuView::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_item_ = -1;
        hovered_mode_btn_ = false;
        hovered_power_btn_ = false;
        hovered_power_item_ = -1;
        invalidate();
    }
}

} // namespace desktop
