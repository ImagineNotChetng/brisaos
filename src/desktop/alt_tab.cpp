#include "alt_tab.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "theme.hpp"
#include "widgets.hpp"

#include <linux/input-event-codes.h>
#include <string.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

const char *fallback_icon_name(const char *app_id, const char *title) {
    if (app_id && (strstr(app_id, "havoc") || strstr(app_id, "terminal") || strstr(app_id, "bterm"))) {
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
    if (title && strstr(title, "Terminal")) {
        return "app-terminal";
    }
    return "apps";
}

} // namespace

AltTabView::AltTabView() : selected_idx_(-1), hovered_idx_(-1), first_visible_(0) {
    set_focusable(true);
    set_accessible_name(ui::tr("alttab.title"));
}

AltTabView::~AltTabView() = default;

void AltTabView::begin_session(const ui::Vec<ToplevelInfo> &toplevels, const AppRegistry *registry,
                               bool backwards) {
    entries_.clear();
    const char *lang = ui::i18n().current_locale();

    for (size_t i = 0; i < toplevels.size(); i++) {
        const ToplevelInfo &tl = toplevels[i];
        SwitchEntry e;
        e.toplevel_id = tl.id;
        e.minimized = tl.minimized;
        e.mru_seq = tl.mru_seq;

        const AppDescriptor *desc =
            registry ? registry->find_by_app_id(tl.app_id.c_str()) : nullptr;
        if (desc) {
            e.icon_name = desc->icon_name;
            e.app_label = desc->localized_name(lang);
        } else {
            e.icon_name = fallback_icon_name(tl.app_id.c_str(), tl.title.c_str());
            e.app_label = !tl.app_id.empty() ? tl.app_id : ui::String("Window");
        }
        e.title = !tl.title.empty() ? tl.title : e.app_label;
        entries_.push_back(ui::move(e));
    }

    /* Sort entries in descending MRU order (most recently activated window first). */
    for (size_t i = 1; i < entries_.size(); i++) {
        SwitchEntry key = ui::move(entries_[i]);
        size_t j = i;
        while (j > 0 && key.mru_seq > entries_[j - 1].mru_seq) {
            entries_[j] = ui::move(entries_[j - 1]);
            j--;
        }
        entries_[j] = ui::move(key);
    }

    hovered_idx_ = -1;
    first_visible_ = 0;
    if (entries_.empty()) {
        selected_idx_ = -1;
    } else if (entries_.size() == 1) {
        selected_idx_ = 0;
    } else {
        selected_idx_ = backwards ? static_cast<int32_t>(entries_.size() - 1) : 1;
    }
    sync_scroll_window();
    invalidate();
}

void AltTabView::step(int32_t delta) {
    if (entries_.empty()) {
        return;
    }
    int32_t n = static_cast<int32_t>(entries_.size());
    if (selected_idx_ < 0) {
        selected_idx_ = 0;
    } else {
        selected_idx_ = (selected_idx_ + delta) % n;
        if (selected_idx_ < 0) {
            selected_idx_ += n;
        }
    }
    sync_scroll_window();
    invalidate();
}

uint32_t AltTabView::selected_toplevel_id() const {
    if (selected_idx_ < 0 || static_cast<size_t>(selected_idx_) >= entries_.size()) {
        return 0;
    }
    return entries_[static_cast<size_t>(selected_idx_)].toplevel_id;
}

const AltTabView::SwitchEntry *AltTabView::entry_at(size_t i) const {
    return i < entries_.size() ? &entries_[i] : nullptr;
}

void AltTabView::sync_scroll_window() {
    if (selected_idx_ < 0 || entries_.size() <= MAX_VISIBLE_CARDS) {
        first_visible_ = 0;
        return;
    }
    size_t sel = static_cast<size_t>(selected_idx_);
    if (sel < first_visible_) {
        first_visible_ = sel;
    } else if (sel >= first_visible_ + MAX_VISIBLE_CARDS) {
        first_visible_ = sel - MAX_VISIBLE_CARDS + 1;
    }
    if (first_visible_ + MAX_VISIBLE_CARDS > entries_.size()) {
        first_visible_ = entries_.size() - MAX_VISIBLE_CARDS;
    }
}

ui::Size AltTabView::preferred_panel_size() const {
    size_t vis = entries_.size();
    if (vis == 0) vis = 1;
    if (vis > MAX_VISIBLE_CARDS) vis = MAX_VISIBLE_CARDS;
    int32_t w = PAD_X * 2 + static_cast<int32_t>(vis) * CARD_W +
                static_cast<int32_t>(vis - 1) * CARD_GAP;
    int32_t h = PAD_TOP + HEADER_H + 10 + CARD_H + PAD_BOTTOM;
    return ui::Size{w, h};
}

gfx::Rect AltTabView::card_rect(size_t vis_slot) const {
    int32_t x = bounds_.x + PAD_X + static_cast<int32_t>(vis_slot) * (CARD_W + CARD_GAP);
    int32_t y = bounds_.y + PAD_TOP + HEADER_H + 10;
    return gfx::Rect{x, y, CARD_W, CARD_H};
}

int32_t AltTabView::hit_test_card(int32_t x, int32_t y) const {
    size_t vis_end = first_visible_ + MAX_VISIBLE_CARDS;
    if (vis_end > entries_.size()) {
        vis_end = entries_.size();
    }
    for (size_t i = first_visible_; i < vis_end; i++) {
        if (rect_contains(card_rect(i - first_visible_), x, y)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

ui::Size AltTabView::measure(ui::Size available) {
    ui::Size pref = preferred_panel_size();
    int32_t w = available.w > 0 ? ui::min(available.w, pref.w) : pref.w;
    int32_t h = available.h > 0 ? ui::min(available.h, pref.h) : pref.h;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void AltTabView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
}

void AltTabView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &th = ui::active_theme();
    const ui::WidgetPalette &pal = ui::active_palette();
    bool dark = (th.mode == ui::ThemeMode::Dark);
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    gfx::Color panel_bg = hc ? pal.window_bg
                             : (dark ? gfx::Color::rgb(30, 34, 44) : gfx::Color::rgb(244, 247, 252));
    gfx::Color border =
        hc ? pal.ctrl_border_strong
           : (dark ? gfx::Color::rgb(68, 76, 92) : gfx::Color::rgb(206, 216, 230));
    gfx::Color card_bg =
        hc ? pal.surface_bg : (dark ? gfx::Color::rgb(42, 47, 60) : gfx::Color::rgb(255, 255, 255));
    gfx::Color card_hover =
        hc ? pal.ctrl_hover : (dark ? gfx::Color::rgb(52, 58, 74) : gfx::Color::rgb(236, 242, 250));

    ctx.fill_rounded_rect(bounds_, 12, panel_bg);
    ctx.stroke_rounded_rect(bounds_, 12, 1, border);

    const gfx::Font *hdr_font = ui::fonts().get(ui::FontRole::SemiBold, 14, ctx.scale_120());
    const gfx::Font *body_font = ui::fonts().get_style(ui::TextStyle::Body, ctx.scale_120());
    const gfx::Font *cap_font = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());

    if (hdr_font) {
        const char *hdr = ui::tr("alttab.title");
        if (selected_idx_ >= 0 && static_cast<size_t>(selected_idx_) < entries_.size()) {
            hdr = entries_[static_cast<size_t>(selected_idx_)].title.c_str();
        }
        ctx.draw_text(*hdr_font, bounds_.x + PAD_X, bounds_.y + PAD_TOP + 2, hdr, pal.text_primary);
    }

    if (entries_.empty()) {
        if (body_font) {
            ctx.draw_text(*body_font, bounds_.x + PAD_X, bounds_.y + PAD_TOP + HEADER_H + 34,
                          ui::tr("alttab.empty"), pal.text_secondary);
        }
        return;
    }

    size_t vis_end = first_visible_ + MAX_VISIBLE_CARDS;
    if (vis_end > entries_.size()) {
        vis_end = entries_.size();
    }
    for (size_t i = first_visible_; i < vis_end; i++) {
        gfx::Rect r = card_rect(i - first_visible_);
        const SwitchEntry &e = entries_[i];
        bool is_sel = (static_cast<int32_t>(i) == selected_idx_);
        bool is_hov = (static_cast<int32_t>(i) == hovered_idx_);

        ctx.fill_rounded_rect(r, 8, is_hov ? card_hover : card_bg);
        if (is_sel) {
            ctx.stroke_rounded_rect(r, 8, 2, pal.accent);
        } else {
            ctx.stroke_rounded_rect(r, 8, 1, border);
        }

        /* Centered icon preview area inside card. */
        gfx::Rect ico_box{r.x + (r.w - 44) / 2, r.y + 16, 44, 44};
        const char *iname = e.icon_name.empty() ? "apps" : e.icon_name.c_str();
        if (ui::icons().is_color_icon(iname)) {
            ui::icons().draw(ctx, iname, ico_box.x + 4, ico_box.y + 4, 36,
                             gfx::Color::rgb(255, 255, 255));
        } else {
            ctx.fill_rounded_rect(ico_box, 10, is_sel ? pal.selection_bg : panel_bg);
            ui::icons().draw(ctx, iname, ico_box.x + 10, ico_box.y + 10, 24,
                             is_sel ? pal.accent : pal.text_primary);
        }

        if (cap_font && ctx.push_clip(gfx::Rect{r.x + 8, r.y + 66, r.w - 16, 40})) {
            gfx::TextMetrics tm = cap_font->measure_text(e.title.c_str());
            int32_t tw = ui::phys_to_logical(tm.width, ctx.scale_120());
            int32_t tx = r.x + ui::max(8, (r.w - tw) / 2);
            ctx.draw_text(*cap_font, tx, r.y + 68, e.title.c_str(), pal.text_primary);

            const char *sub = e.minimized ? ui::tr("alttab.minimized") : e.app_label.c_str();
            gfx::TextMetrics sm = cap_font->measure_text(sub);
            int32_t sw = ui::phys_to_logical(sm.width, ctx.scale_120());
            int32_t sx = r.x + ui::max(8, (r.w - sw) / 2);
            ctx.draw_text(*cap_font, sx, r.y + 86, sub, pal.text_secondary);
            ctx.pop_clip();
        }
    }
}

bool AltTabView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        int32_t idx = hit_test_card(ev.x, ev.y);
        if (idx != hovered_idx_) {
            hovered_idx_ = idx;
            invalidate();
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        int32_t idx = hit_test_card(ev.x, ev.y);
        if (idx >= 0) {
            selected_idx_ = idx;
            uint32_t tid = selected_toplevel_id();
            if (tid > 0 && on_commit) {
                on_commit(tid);
            }
            return true;
        }
    }
    return false;
}

bool AltTabView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind != ui::KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_ESC) {
        if (on_cancel) on_cancel();
        return true;
    }
    if (ev.keycode == KEY_RIGHT) {
        step(1);
        return true;
    }
    if (ev.keycode == KEY_LEFT) {
        step(-1);
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        uint32_t tid = selected_toplevel_id();
        if (tid > 0 && on_commit) on_commit(tid);
        return true;
    }
    return false;
}

void AltTabView::on_hover_changed(bool hovered) {
    if (!hovered && hovered_idx_ >= 0) {
        hovered_idx_ = -1;
        invalidate();
    }
}

} // namespace desktop
