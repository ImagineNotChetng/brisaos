#include "desktop_view.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "theme.hpp"

#include <linux/input-event-codes.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

DesktopView::DesktopView()
    : show_icons_(true), selected_idx_(-1), hovered_idx_(-1) {
    set_focusable(true);
    set_accessible_name("Desktop");
}

DesktopView::~DesktopView() {
    context_menu_.close();
}

void DesktopView::set_show_icons(bool show) {
    if (show_icons_ == show) {
        return;
    }
    show_icons_ = show;
    if (!show_icons_) {
        selected_idx_ = -1;
        hovered_idx_ = -1;
    }
    invalidate();
}

void DesktopView::clear_items() {
    items_.clear();
    selected_idx_ = -1;
    hovered_idx_ = -1;
    invalidate();
}

void DesktopView::add_item(const DesktopItem &item) {
    items_.push_back(item);
    invalidate();
}

void DesktopView::set_selected_index(int32_t index) {
    if (index < -1 || index >= static_cast<int32_t>(items_.size())) {
        index = -1;
    }
    if (selected_idx_ == index) {
        return;
    }
    int32_t prev = selected_idx_;
    selected_idx_ = index;
    invalidate_tile(prev);
    invalidate_tile(selected_idx_);
}

int32_t DesktopView::rows_per_column() const {
    int32_t avail_h = bounds_.h - GRID_PAD_Y - BOTTOM_SAFE_INSET;
    int32_t step_y = TILE_H + TILE_GAP_Y;
    int32_t rows = avail_h > 0 ? (avail_h + TILE_GAP_Y) / step_y : 1;
    return rows > 0 ? rows : 1;
}

gfx::Rect DesktopView::tile_rect(size_t index) const {
    int32_t rows = rows_per_column();
    int32_t col = static_cast<int32_t>(index) / rows;
    int32_t row = static_cast<int32_t>(index) % rows;
    int32_t x = bounds_.x + GRID_PAD_X + col * (TILE_W + TILE_GAP_X);
    int32_t y = bounds_.y + GRID_PAD_Y + row * (TILE_H + TILE_GAP_Y);
    return gfx::Rect{x, y, TILE_W, TILE_H};
}

int32_t DesktopView::tile_at_point(int32_t x, int32_t y) const {
    if (!show_icons_) {
        return -1;
    }
    for (size_t i = 0; i < items_.size(); i++) {
        if (rect_contains(tile_rect(i), x, y)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

void DesktopView::invalidate_tile(int32_t idx) {
    if (idx >= 0 && static_cast<size_t>(idx) < items_.size()) {
        invalidate_rect(tile_rect(static_cast<size_t>(idx)));
    }
}

void DesktopView::on_theme_changed(ui::ThemeMode mode) {
    if (!wallpaper_.has_custom_file()) {
        wallpaper_.use_theme_default(mode);
    }
    invalidate();
}

ui::Size DesktopView::measure(ui::Size available) {
    return available;
}

void DesktopView::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
}

void DesktopView::paint(ui::PaintContext &ctx) {
    int32_t phys_w = ctx.canvas().width();
    int32_t phys_h = ctx.canvas().height();
    wallpaper_.paint(ctx.canvas(), ctx.canvas().clip(), phys_w, phys_h);

    if (!show_icons_ || items_.empty()) {
        return;
    }

    const ui::ThemeTokens &t = ui::active_theme();
    const gfx::Font *font = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    bool light_mode = (t.mode == ui::ThemeMode::Light);

    for (size_t i = 0; i < items_.size(); i++) {
        gfx::Rect r = tile_rect(i);
        if (r.intersect(ctx.clip_logical()).empty()) {
            continue;
        }
        bool is_sel = (static_cast<int32_t>(i) == selected_idx_);
        bool is_hov = (static_cast<int32_t>(i) == hovered_idx_);

        if (is_sel) {
            gfx::Color fill = light_mode ? gfx::Color::rgba(255, 255, 255, 110)
                                         : gfx::Color::rgba(255, 255, 255, 52);
            gfx::Color border =
                (t.mode == ui::ThemeMode::HighContrast) ? t.focus_outer : t.accent;
            ctx.fill_rounded_rect(r, t.radius_control + 2, fill);
            ctx.stroke_rounded_rect(r, t.radius_control + 2, 1, border);
        } else if (is_hov) {
            gfx::Color fill = light_mode ? gfx::Color::rgba(255, 255, 255, 76)
                                         : gfx::Color::rgba(255, 255, 255, 32);
            ctx.fill_rounded_rect(r, t.radius_control + 2, fill);
        }

        /* Icon badge backing for monochrome glyphs; full-color PNG app icons render directly. */
        int32_t badge_sz = 44;
        gfx::Rect badge{r.x + (r.w - badge_sz) / 2, r.y + 8, badge_sz, badge_sz};
        const char *ico_name = items_[i].icon_name.empty() ? "file" : items_[i].icon_name.c_str();
        if (ui::icons().is_color_icon(ico_name)) {
            int32_t ico_sz = 40;
            int32_t ico_x = badge.x + (badge.w - ico_sz) / 2;
            int32_t ico_y = badge.y + (badge.h - ico_sz) / 2;
            ui::icons().draw(ctx, ico_name, ico_x, ico_y, ico_sz, gfx::Color::rgb(255, 255, 255));
        } else {
            gfx::Color badge_bg = (t.mode == ui::ThemeMode::HighContrast)
                                      ? gfx::Color::rgb(0, 0, 0)
                                      : (light_mode ? gfx::Color::rgba(255, 255, 255, 200)
                                                    : gfx::Color::rgba(24, 34, 52, 210));
            gfx::Color badge_border = (t.mode == ui::ThemeMode::HighContrast)
                                          ? t.ctrl_border_strong
                                          : (light_mode ? gfx::Color::rgba(0, 0, 0, 28)
                                                        : gfx::Color::rgba(255, 255, 255, 36));
            ctx.fill_rounded_rect(badge, 10, badge_bg);
            ctx.stroke_rounded_rect(badge, 10, 1, badge_border);

            int32_t ico_sz = 24;
            int32_t ico_x = badge.x + (badge.w - ico_sz) / 2;
            int32_t ico_y = badge.y + (badge.h - ico_sz) / 2;
            gfx::Color ico_tint =
                (t.mode == ui::ThemeMode::HighContrast) ? t.text_primary : t.accent;
            ui::icons().draw(ctx, ico_name, ico_x, ico_y, ico_sz, ico_tint);
        }

        /* Centered icon label with soft contrast pill/shadow for readability. */
        if (font && font->valid() && !items_[i].label.empty()) {
            gfx::TextOptions opts;
            opts.max_width = r.w - 8;
            opts.align = gfx::TextAlign::Center;
            int32_t tx = r.x + 4;
            int32_t ty = badge.y + badge.h + 6;
            if (t.mode == ui::ThemeMode::HighContrast) {
                ctx.fill_rounded_rect(gfx::Rect{r.x + 2, ty - 2, r.w - 4, 30}, 4,
                                      gfx::Color::rgb(0, 0, 0));
                ctx.draw_text(*font, tx, ty, items_[i].label.c_str(), t.text_primary, opts);
            } else {
                gfx::Color shadow = light_mode ? gfx::Color::rgba(255, 255, 255, 190)
                                               : gfx::Color::rgba(0, 0, 0, 200);
                gfx::Color fg = light_mode ? gfx::Color::rgb(16, 24, 38)
                                           : gfx::Color::rgb(245, 248, 255);
                ctx.draw_text(*font, tx, ty + 1, items_[i].label.c_str(), shadow, opts);
                ctx.draw_text(*font, tx, ty, items_[i].label.c_str(), fg, opts);
            }
        }
    }
}

void DesktopView::open_context_menu(int32_t x, int32_t y) {
    if (!host_) {
        return;
    }
    context_menu_.close();
    context_menu_.clear_items();

    const char *toggle_lbl =
        show_icons_ ? ui::tr("desktop.hide_icons") : ui::tr("desktop.show_icons");
    context_menu_.add_item(
        ui::MenuItem::action(toggle_lbl, [this]() { set_show_icons(!show_icons_); }));

    context_menu_.add_item(ui::MenuItem::action(ui::tr("desktop.toggle_theme"), [this]() {
        ui::ThemeMode next = (ui::active_theme_mode() == ui::ThemeMode::Dark)
                                 ? ui::ThemeMode::Light
                                 : ui::ThemeMode::Dark;
        if (on_request_theme) {
            on_request_theme(next);
        } else {
            ui::set_theme(next);
            on_theme_changed(next);
        }
    }));

    if (!items_.empty()) {
        context_menu_.add_item(ui::MenuItem::sep());
        size_t max_entries = items_.size() < 4 ? items_.size() : 4;
        for (size_t i = 0; i < max_entries; i++) {
            DesktopItem copy = items_[i];
            context_menu_.add_item(ui::MenuItem::action(copy.label.c_str(), [this, copy]() {
                if (on_launch) {
                    on_launch(copy);
                }
            }));
        }
    }

    context_menu_.show_at(host_, x, y);
}

bool DesktopView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        int32_t next = tile_at_point(ev.x, ev.y);
        if (next != hovered_idx_) {
            int32_t prev = hovered_idx_;
            hovered_idx_ = next;
            invalidate_tile(prev);
            invalidate_tile(hovered_idx_);
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Leave) {
        if (hovered_idx_ >= 0) {
            int32_t prev = hovered_idx_;
            hovered_idx_ = -1;
            invalidate_tile(prev);
        }
        return false;
    }
    if (ev.kind == ui::PointerEventKind::Down) {
        if (ev.button == ui::MouseButton::Right) {
            int32_t hit = tile_at_point(ev.x, ev.y);
            if (hit >= 0) {
                set_selected_index(hit);
            }
            open_context_menu(ev.x, ev.y);
            return true;
        }
        if (ev.button == ui::MouseButton::Left) {
            if (on_desktop_clicked) {
                on_desktop_clicked();
            }
            int32_t hit = tile_at_point(ev.x, ev.y);
            set_selected_index(hit);
            if (hit >= 0 && ev.click_count >= 2 && on_launch) {
                on_launch(items_[static_cast<size_t>(hit)]);
            }
            return true;
        }
    }
    return false;
}

bool DesktopView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind != ui::KeyEventKind::Down || !show_icons_ || items_.empty()) {
        return false;
    }
    int32_t count = static_cast<int32_t>(items_.size());
    int32_t rows = rows_per_column();

    if (ev.keycode == KEY_ESC) {
        set_selected_index(-1);
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER || ev.keycode == KEY_SPACE) {
        if (selected_idx_ >= 0 && selected_idx_ < count && on_launch) {
            on_launch(items_[static_cast<size_t>(selected_idx_)]);
            return true;
        }
        return false;
    }
    if (ev.keycode == KEY_DOWN) {
        int32_t next = (selected_idx_ < 0) ? 0 : (selected_idx_ + 1 < count ? selected_idx_ + 1 : 0);
        set_selected_index(next);
        return true;
    }
    if (ev.keycode == KEY_UP) {
        int32_t next = (selected_idx_ <= 0) ? (count - 1) : (selected_idx_ - 1);
        set_selected_index(next);
        return true;
    }
    if (ev.keycode == KEY_RIGHT) {
        int32_t next = (selected_idx_ < 0) ? 0 : selected_idx_ + rows;
        if (next >= count) next = count - 1;
        set_selected_index(next);
        return true;
    }
    if (ev.keycode == KEY_LEFT) {
        int32_t next = (selected_idx_ < 0) ? 0 : selected_idx_ - rows;
        if (next < 0) next = 0;
        set_selected_index(next);
        return true;
    }
    return false;
}

void DesktopView::on_hover_changed(bool hovered) {
    if (!hovered && hovered_idx_ >= 0) {
        int32_t prev = hovered_idx_;
        hovered_idx_ = -1;
        invalidate_tile(prev);
    }
}

} // namespace desktop
