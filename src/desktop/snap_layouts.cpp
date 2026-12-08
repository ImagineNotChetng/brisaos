#include "snap_layouts.hpp"

#include "i18n.hpp"
#include "theme.hpp"
#include "widgets.hpp"

#include <linux/input-event-codes.h>
#include <winlinux-shell-v1-client-protocol.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

SnapLayoutsView::SnapLayoutsView()
    : target_id_(0), hovered_tile_(-1), pointer_entered_(false) {
    set_focusable(true);
    set_accessible_name(ui::tr("snap.title"));
}

SnapLayoutsView::~SnapLayoutsView() = default;

void SnapLayoutsView::set_target_toplevel(uint32_t toplevel_id) {
    target_id_ = toplevel_id;
    hovered_tile_ = -1;
    pointer_entered_ = false;
    invalidate();
}

void SnapLayoutsView::rebuild_tiles() {
    tiles_.clear();
    int32_t inner_w = bounds_.w - PAD * 2;
    int32_t inner_h = bounds_.h - PAD * 2;
    if (inner_w < 40 || inner_h < 40) {
        return;
    }
    int32_t gw = (inner_w - GROUP_GAP_X) / 2;
    int32_t gh = (inner_h - GROUP_GAP_Y) / 2;
    int32_t g = 3; /* Gap between tiles inside a layout template. */

    auto add = [&](int32_t x, int32_t y, int32_t w, int32_t h, uint32_t zone) {
        ZoneTile t;
        t.rect = gfx::Rect{x, y, ui::max(1, w), ui::max(1, h)};
        t.zone = zone;
        tiles_.push_back(t);
    };

    /* Group 0 (top-left): 50 / 50 split. */
    int32_t gx0 = bounds_.x + PAD;
    int32_t gy0 = bounds_.y + PAD;
    int32_t half_w = (gw - g) / 2;
    add(gx0, gy0, half_w, gh, ZWINLINUX_SHELL_V1_SNAP_ZONE_LEFT_HALF);
    add(gx0 + half_w + g, gy0, gw - half_w - g, gh, ZWINLINUX_SHELL_V1_SNAP_ZONE_RIGHT_HALF);

    /* Group 1 (top-right): 67 / 33 split. */
    int32_t gx1 = gx0 + gw + GROUP_GAP_X;
    int32_t gy1 = gy0;
    int32_t w67 = ((gw - g) * 2) / 3;
    add(gx1, gy1, w67, gh, ZWINLINUX_SHELL_V1_SNAP_ZONE_LEFT_TWO_THIRDS);
    add(gx1 + w67 + g, gy1, gw - w67 - g, gh, ZWINLINUX_SHELL_V1_SNAP_ZONE_RIGHT_ONE_THIRD);

    /* Group 2 (bottom-left): 3 equal columns. */
    int32_t gx2 = gx0;
    int32_t gy2 = gy0 + gh + GROUP_GAP_Y;
    int32_t tw = (gw - g * 2) / 3;
    add(gx2, gy2, tw, gh, ZWINLINUX_SHELL_V1_SNAP_ZONE_LEFT_THIRD);
    add(gx2 + tw + g, gy2, tw, gh, ZWINLINUX_SHELL_V1_SNAP_ZONE_CENTER_THIRD);
    add(gx2 + (tw + g) * 2, gy2, gw - (tw + g) * 2, gh, ZWINLINUX_SHELL_V1_SNAP_ZONE_RIGHT_THIRD);

    /* Group 3 (bottom-right): 4 quadrants. */
    int32_t gx3 = gx1;
    int32_t gy3 = gy2;
    int32_t qh = (gh - g) / 2;
    add(gx3, gy3, half_w, qh, ZWINLINUX_SHELL_V1_SNAP_ZONE_TOP_LEFT);
    add(gx3 + half_w + g, gy3, gw - half_w - g, qh, ZWINLINUX_SHELL_V1_SNAP_ZONE_TOP_RIGHT);
    add(gx3, gy3 + qh + g, half_w, gh - qh - g, ZWINLINUX_SHELL_V1_SNAP_ZONE_BOTTOM_LEFT);
    add(gx3 + half_w + g, gy3 + qh + g, gw - half_w - g, gh - qh - g,
        ZWINLINUX_SHELL_V1_SNAP_ZONE_BOTTOM_RIGHT);
}

int32_t SnapLayoutsView::hit_test_tile(int32_t x, int32_t y) const {
    for (size_t i = 0; i < tiles_.size(); i++) {
        if (rect_contains(tiles_[i].rect, x, y)) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

ui::Size SnapLayoutsView::measure(ui::Size available) {
    int32_t w = available.w > 0 ? ui::min(available.w, PANEL_W) : PANEL_W;
    int32_t h = available.h > 0 ? ui::min(available.h, PANEL_H) : PANEL_H;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void SnapLayoutsView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    rebuild_tiles();
}

void SnapLayoutsView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &th = ui::active_theme();
    const ui::WidgetPalette &pal = ui::active_palette();
    bool dark = (th.mode == ui::ThemeMode::Dark);
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    gfx::Color bg = hc ? pal.window_bg
                       : (dark ? gfx::Color::rgb(34, 38, 48) : gfx::Color::rgb(248, 250, 254));
    gfx::Color border =
        hc ? pal.ctrl_border_strong
           : (dark ? gfx::Color::rgb(72, 80, 96) : gfx::Color::rgb(204, 214, 228));
    gfx::Color tile_bg =
        hc ? pal.surface_bg : (dark ? gfx::Color::rgb(52, 58, 72) : gfx::Color::rgb(226, 234, 245));
    gfx::Color tile_border =
        hc ? pal.ctrl_border : (dark ? gfx::Color::rgb(82, 92, 110) : gfx::Color::rgb(176, 190, 210));

    ctx.fill_rounded_rect(bounds_, 10, bg);
    ctx.stroke_rounded_rect(bounds_, 10, 1, border);

    for (size_t i = 0; i < tiles_.size(); i++) {
        bool hov = (static_cast<int32_t>(i) == hovered_tile_);
        ctx.fill_rounded_rect(tiles_[i].rect, 4, hov ? pal.accent : tile_bg);
        ctx.stroke_rounded_rect(tiles_[i].rect, 4, 1, hov ? pal.accent : tile_border);
    }
}

bool SnapLayoutsView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        pointer_entered_ = true;
        int32_t idx = hit_test_tile(ev.x, ev.y);
        if (idx != hovered_tile_) {
            hovered_tile_ = idx;
            invalidate();
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        int32_t idx = hit_test_tile(ev.x, ev.y);
        if (idx >= 0 && static_cast<size_t>(idx) < tiles_.size()) {
            uint32_t tid = target_id_;
            uint32_t z = tiles_[static_cast<size_t>(idx)].zone;
            if (on_select_zone && tid > 0) {
                on_select_zone(tid, z);
            }
            if (on_request_close) {
                on_request_close();
            }
            return true;
        }
    }
    return false;
}

bool SnapLayoutsView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind == ui::KeyEventKind::Down && ev.keycode == KEY_ESC) {
        if (on_request_close) {
            on_request_close();
        }
        return true;
    }
    return false;
}

void SnapLayoutsView::on_hover_changed(bool hovered) {
    if (hovered) {
        pointer_entered_ = true;
    } else {
        hovered_tile_ = -1;
        invalidate();
        if (pointer_entered_ && on_request_close) {
            pointer_entered_ = false;
            on_request_close();
        }
    }
}

} // namespace desktop
