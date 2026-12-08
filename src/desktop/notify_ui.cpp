#include "notify_ui.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "theme.hpp"
#include "widgets.hpp"

#include <linux/input-event-codes.h>
#include <stdio.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

void format_hhmm(time_t epoch, char *buf, size_t sz) {
    struct tm tm_buf;
    if (epoch > 0 && localtime_r(&epoch, &tm_buf)) {
        snprintf(buf, sz, "%02d:%02d", tm_buf.tm_hour, tm_buf.tm_min);
    } else {
        snprintf(buf, sz, "--:--");
    }
}

void paint_notification_card(ui::PaintContext &ctx, gfx::Rect r, const Notification &n,
                             bool hovered_card, bool hovered_close, gfx::Rect close_r, bool show_time) {
    const ui::ThemeTokens &th = ui::active_theme();
    const ui::WidgetPalette &pal = ui::active_palette();
    bool dark = (th.mode == ui::ThemeMode::Dark);
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    gfx::Color bg = hc ? pal.window_bg
                       : (dark ? (hovered_card ? gfx::Color::rgb(46, 52, 66)
                                               : gfx::Color::rgb(36, 40, 52))
                               : (hovered_card ? gfx::Color::rgb(255, 255, 255)
                                               : gfx::Color::rgb(248, 250, 254)));
    gfx::Color border =
        hc ? pal.ctrl_border_strong
           : (dark ? gfx::Color::rgb(68, 76, 92) : gfx::Color::rgb(206, 216, 230));
    gfx::Color stripe = (n.urgency == NotifyUrgency::Critical)
                            ? gfx::Color::rgb(212, 48, 48)
                            : pal.accent;

    ctx.fill_rounded_rect(r, 8, bg);
    ctx.stroke_rounded_rect(r, 8, 1, border);
    ctx.fill_rounded_rect(gfx::Rect{r.x + 2, r.y + 10, 3, ui::max(1, r.h - 20)}, 2, stripe);

    gfx::Rect ico_box{r.x + 14, r.y + 16, 30, 30};
    ctx.fill_rounded_rect(ico_box, 6, pal.selection_bg);
    const char *iname = n.icon_name.empty() ? "bell" : n.icon_name.c_str();
    ui::icons().draw(ctx, iname, ico_box.x + 6, ico_box.y + 6, 18, stripe);

    const gfx::Font *cap = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());
    const gfx::Font *semi = ui::fonts().get(ui::FontRole::SemiBold, 13, ctx.scale_120());
    const gfx::Font *body = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());

    int32_t tx = ico_box.x + ico_box.w + 10;
    int32_t tw = ui::max(1, close_r.x - tx - 6);
    if (ctx.push_clip(gfx::Rect{tx, r.y + 6, tw, ui::max(1, r.h - 12)})) {
        if (cap) {
            if (show_time) {
                char tbuf[16];
                format_hhmm(n.created_epoch, tbuf, sizeof(tbuf));
                ui::String meta = ui::String::format("%s  %s", n.app_name.c_str(), tbuf);
                ctx.draw_text(*cap, tx, r.y + 10, meta.c_str(), pal.text_secondary);
            } else {
                ctx.draw_text(*cap, tx, r.y + 10, n.app_name.c_str(), pal.text_secondary);
            }
        }
        if (semi) {
            ctx.draw_text(*semi, tx, r.y + 28, n.summary.c_str(), pal.text_primary);
        }
        if (body && !n.body.empty()) {
            ctx.draw_text(*body, tx, r.y + 48, n.body.c_str(), pal.text_secondary);
        }
        ctx.pop_clip();
    }

    if (hovered_close) {
        gfx::Color hov = dark ? gfx::Color::rgba(255, 255, 255, 24) : gfx::Color::rgba(0, 0, 0, 14);
        ctx.fill_rounded_rect(close_r, 4, hov);
    }
    ui::icons().draw(ctx, "close", close_r.x + 5, close_r.y + 5, 14, pal.text_secondary);
}

} // namespace

/* ---------------- ToastPopupView ---------------- */

ToastPopupView::ToastPopupView() : hovered_card_(-1), hovered_close_(-1) {
    set_accessible_name(ui::tr("notify.title"));
}

ToastPopupView::~ToastPopupView() = default;

void ToastPopupView::sync_store(const NotificationStore &store) {
    visible_.clear();
    const ui::Vec<Notification> &all = store.items();
    for (size_t i = all.size(); i > 0 && visible_.size() < MAX_VISIBLE; i--) {
        if (all[i - 1].toast_visible) {
            visible_.push_back(all[i - 1]);
        }
    }
    hovered_card_ = -1;
    hovered_close_ = -1;
    invalidate();
}

ui::Size ToastPopupView::preferred_size() const {
    if (visible_.empty()) {
        return ui::Size{TOAST_W, CARD_H};
    }
    int32_t n = static_cast<int32_t>(visible_.size());
    return ui::Size{TOAST_W, n * CARD_H + (n - 1) * CARD_GAP};
}

gfx::Rect ToastPopupView::card_rect(size_t i) const {
    int32_t y = bounds_.y + static_cast<int32_t>(i) * (CARD_H + CARD_GAP);
    return gfx::Rect{bounds_.x, y, bounds_.w, CARD_H};
}

gfx::Rect ToastPopupView::close_rect(gfx::Rect card) const {
    return gfx::Rect{card.x + card.w - 30, card.y + 8, 24, 24};
}

ui::Size ToastPopupView::measure(ui::Size available) {
    ui::Size p = preferred_size();
    int32_t w = available.w > 0 ? ui::min(available.w, p.w) : p.w;
    int32_t h = available.h > 0 ? ui::min(available.h, p.h) : p.h;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void ToastPopupView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
}

void ToastPopupView::paint(ui::PaintContext &ctx) {
    for (size_t i = 0; i < visible_.size(); i++) {
        gfx::Rect r = card_rect(i);
        gfx::Rect cr = close_rect(r);
        paint_notification_card(ctx, r, visible_[i],
                                static_cast<int32_t>(i) == hovered_card_,
                                static_cast<int32_t>(i) == hovered_close_, cr, false);
    }
}

bool ToastPopupView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        int32_t hc = -1;
        int32_t hx = -1;
        for (size_t i = 0; i < visible_.size(); i++) {
            gfx::Rect r = card_rect(i);
            if (rect_contains(r, ev.x, ev.y)) {
                hc = static_cast<int32_t>(i);
                if (rect_contains(close_rect(r), ev.x, ev.y)) {
                    hx = static_cast<int32_t>(i);
                }
                break;
            }
        }
        if (hc != hovered_card_ || hx != hovered_close_) {
            hovered_card_ = hc;
            hovered_close_ = hx;
            invalidate();
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        for (size_t i = 0; i < visible_.size(); i++) {
            gfx::Rect r = card_rect(i);
            if (rect_contains(r, ev.x, ev.y)) {
                uint32_t id = visible_[i].id;
                if (rect_contains(close_rect(r), ev.x, ev.y)) {
                    if (on_dismiss_toast) on_dismiss_toast(id);
                } else {
                    if (on_click_toast) on_click_toast(id);
                }
                return true;
            }
        }
    }
    return false;
}

void ToastPopupView::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_card_ = -1;
        hovered_close_ = -1;
        invalidate();
    }
}

/* ---------------- NotificationCenterView ---------------- */

NotificationCenterView::NotificationCenterView()
    : dnd_(false), scroll_y_(0), hovered_dnd_(false), hovered_clear_(false), hovered_close_(-1) {
    set_focusable(true);
    set_accessible_name(ui::tr("notify.title"));
}

NotificationCenterView::~NotificationCenterView() = default;

void NotificationCenterView::sync_store(const NotificationStore &store) {
    items_.clear();
    const ui::Vec<Notification> &all = store.items();
    for (size_t i = all.size(); i > 0; i--) {
        items_.push_back(all[i - 1]);
    }
    dnd_ = store.dnd();
    int32_t max_sy = max_scroll_y();
    if (scroll_y_ > max_sy) scroll_y_ = max_sy;
    if (scroll_y_ < 0) scroll_y_ = 0;
    hovered_close_ = -1;
    invalidate();
}

int32_t NotificationCenterView::max_scroll_y() const {
    if (list_rect_.h <= 0 || items_.empty()) {
        return 0;
    }
    int32_t n = static_cast<int32_t>(items_.size());
    int32_t total = n * CARD_H + (n - 1) * CARD_GAP;
    return total > list_rect_.h ? (total - list_rect_.h) : 0;
}

gfx::Rect NotificationCenterView::item_rect(size_t i) const {
    int32_t y = list_rect_.y + static_cast<int32_t>(i) * (CARD_H + CARD_GAP) - scroll_y_;
    return gfx::Rect{list_rect_.x, y, list_rect_.w, CARD_H};
}

gfx::Rect NotificationCenterView::item_close_rect(gfx::Rect card) const {
    return gfx::Rect{card.x + card.w - 30, card.y + 8, 24, 24};
}

ui::Size NotificationCenterView::measure(ui::Size available) {
    int32_t w = available.w > 0 ? ui::min(available.w, PANEL_W) : PANEL_W;
    int32_t h = available.h > 0 ? ui::min(available.h, PANEL_H) : PANEL_H;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void NotificationCenterView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    clear_btn_rect_ = gfx::Rect{bounds.x + bounds.w - PAD - 78, bounds.y + 12, 78, 28};
    dnd_btn_rect_ = gfx::Rect{clear_btn_rect_.x - 8 - 32, bounds.y + 12, 32, 28};
    list_rect_ = gfx::Rect{bounds.x + PAD, bounds.y + HEADER_H + 6, ui::max(1, bounds.w - PAD * 2),
                           ui::max(1, bounds.h - HEADER_H - PAD - 6)};
}

void NotificationCenterView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &th = ui::active_theme();
    const ui::WidgetPalette &pal = ui::active_palette();
    bool dark = (th.mode == ui::ThemeMode::Dark);
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    gfx::Color panel_bg = hc ? pal.window_bg
                             : (dark ? gfx::Color::rgb(28, 32, 42) : gfx::Color::rgb(242, 246, 252));
    gfx::Color border =
        hc ? pal.ctrl_border_strong
           : (dark ? gfx::Color::rgb(64, 72, 86) : gfx::Color::rgb(206, 216, 230));
    gfx::Color hover_bg =
        hc ? pal.ctrl_hover
           : (dark ? gfx::Color::rgba(255, 255, 255, 22) : gfx::Color::rgba(0, 0, 0, 12));

    ctx.fill_rounded_rect(bounds_, 10, panel_bg);
    ctx.stroke_rounded_rect(bounds_, 10, 1, border);

    const gfx::Font *hdr_font = ui::fonts().get(ui::FontRole::SemiBold, 15, ctx.scale_120());
    const gfx::Font *body_font = ui::fonts().get_style(ui::TextStyle::Body, ctx.scale_120());
    const gfx::Font *cap_font = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());

    if (hdr_font) {
        ctx.draw_text(*hdr_font, bounds_.x + PAD, bounds_.y + 16, ui::tr("notify.title"),
                      pal.text_primary);
    }

    /* Do Not Disturb toggle pill (moon icon). */
    gfx::Color dnd_bg = dnd_ ? pal.accent : (hovered_dnd_ ? hover_bg : pal.ctrl_fill);
    ctx.fill_rounded_rect(dnd_btn_rect_, 5, dnd_bg);
    ctx.stroke_rounded_rect(dnd_btn_rect_, 5, 1, dnd_ ? pal.accent : pal.ctrl_border);
    ui::icons().draw(ctx, "moon", dnd_btn_rect_.x + 8, dnd_btn_rect_.y + 6, 16,
                     dnd_ ? pal.text_on_accent : pal.text_primary);

    /* Clear all button. */
    gfx::Color clr_bg = hovered_clear_ ? hover_bg : pal.ctrl_fill;
    ctx.fill_rounded_rect(clear_btn_rect_, 5, clr_bg);
    ctx.stroke_rounded_rect(clear_btn_rect_, 5, 1, pal.ctrl_border);
    if (cap_font) {
        const char *lbl = ui::tr("notify.clear_all");
        gfx::TextMetrics m = cap_font->measure_text(lbl);
        int32_t lw = ui::phys_to_logical(m.width, ctx.scale_120());
        int32_t lh = ui::phys_to_logical(cap_font->line_height(), ctx.scale_120());
        ctx.draw_text(*cap_font, clear_btn_rect_.x + (clear_btn_rect_.w - lw) / 2,
                      clear_btn_rect_.y + (clear_btn_rect_.h - lh) / 2, lbl, pal.text_primary);
    }

    ctx.fill_rect(gfx::Rect{bounds_.x + PAD, bounds_.y + HEADER_H, bounds_.w - PAD * 2, 1}, border);

    if (ctx.push_clip(list_rect_)) {
        if (items_.empty()) {
            ui::icons().draw(ctx, "bell", list_rect_.x + (list_rect_.w - 32) / 2,
                             list_rect_.y + list_rect_.h / 3 - 18, 32, pal.text_secondary);
            if (body_font) {
                const char *msg = ui::tr("notify.empty");
                gfx::TextMetrics m = body_font->measure_text(msg);
                int32_t mw = ui::phys_to_logical(m.width, ctx.scale_120());
                ctx.draw_text(*body_font, list_rect_.x + (list_rect_.w - mw) / 2,
                              list_rect_.y + list_rect_.h / 3 + 22, msg, pal.text_secondary);
            }
        } else {
            for (size_t i = 0; i < items_.size(); i++) {
                gfx::Rect r = item_rect(i);
                if (r.y + r.h < list_rect_.y || r.y > list_rect_.y + list_rect_.h) {
                    continue;
                }
                gfx::Rect cr = item_close_rect(r);
                paint_notification_card(ctx, r, items_[i], false,
                                        static_cast<int32_t>(i) == hovered_close_, cr, true);
            }
        }
        ctx.pop_clip();
    }
}

bool NotificationCenterView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        bool hd = rect_contains(dnd_btn_rect_, ev.x, ev.y);
        bool hc = rect_contains(clear_btn_rect_, ev.x, ev.y);
        int32_t hx = -1;
        if (rect_contains(list_rect_, ev.x, ev.y)) {
            for (size_t i = 0; i < items_.size(); i++) {
                if (rect_contains(item_close_rect(item_rect(i)), ev.x, ev.y)) {
                    hx = static_cast<int32_t>(i);
                    break;
                }
            }
        }
        if (hd != hovered_dnd_ || hc != hovered_clear_ || hx != hovered_close_) {
            hovered_dnd_ = hd;
            hovered_clear_ = hc;
            hovered_close_ = hx;
            invalidate();
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        if (rect_contains(dnd_btn_rect_, ev.x, ev.y)) {
            if (on_toggle_dnd) on_toggle_dnd(!dnd_);
            return true;
        }
        if (rect_contains(clear_btn_rect_, ev.x, ev.y)) {
            if (on_clear_all) on_clear_all();
            return true;
        }
        if (rect_contains(list_rect_, ev.x, ev.y)) {
            for (size_t i = 0; i < items_.size(); i++) {
                if (rect_contains(item_close_rect(item_rect(i)), ev.x, ev.y)) {
                    if (on_remove_item) on_remove_item(items_[i].id);
                    return true;
                }
            }
        }
    }
    return false;
}

bool NotificationCenterView::on_wheel(const ui::WheelEvent &ev) {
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

bool NotificationCenterView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind == ui::KeyEventKind::Down && ev.keycode == KEY_ESC) {
        if (on_request_close) on_request_close();
        return true;
    }
    return false;
}

void NotificationCenterView::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_dnd_ = false;
        hovered_clear_ = false;
        hovered_close_ = -1;
        invalidate();
    }
}

} // namespace desktop
