#include "quick_settings.hpp"

#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"

#include <linux/input-event-codes.h>
#include <stdio.h>

namespace desktop {

namespace {

bool rect_contains(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

QuickSettingsView::QuickSettingsView()
    : brightness_slider_(nullptr),
      volume_slider_(nullptr),
      syncing_sliders_(false),
      theme_mode_(ui::ThemeMode::Light),
      dnd_(false),
      brightness_(80),
      volume_(70),
      muted_(false),
      hovered_tile_(-1),
      hovered_mute_(false),
      hovered_settings_(false) {
    set_focusable(true);
    set_accessible_name(ui::tr("taskbar.quick_settings"));

    brightness_slider_ = new ui::Slider(0.0f, 100.0f, 80.0f);
    brightness_slider_->set_step(5.0f);
    brightness_slider_->on_change = [this](float v) {
        if (syncing_sliders_) return;
        brightness_ = static_cast<int32_t>(v + 0.5f);
        invalidate();
        if (on_brightness_changed) on_brightness_changed(brightness_);
    };
    add_child(brightness_slider_);

    volume_slider_ = new ui::Slider(0.0f, 100.0f, 70.0f);
    volume_slider_->set_step(5.0f);
    volume_slider_->on_change = [this](float v) {
        if (syncing_sliders_) return;
        volume_ = static_cast<int32_t>(v + 0.5f);
        if (volume_ > 0) muted_ = false;
        invalidate();
        if (on_volume_changed) on_volume_changed(volume_);
    };
    add_child(volume_slider_);
}

QuickSettingsView::~QuickSettingsView() = default;

void QuickSettingsView::sync_state(const SystemControls &ctrl, ui::ThemeMode theme, bool dnd) {
    net_ = ctrl.network();
    bat_ = ctrl.battery();
    theme_mode_ = theme;
    dnd_ = dnd;
    brightness_ = ctrl.brightness_percent();
    volume_ = ctrl.volume_percent();
    muted_ = ctrl.volume_muted();

    syncing_sliders_ = true;
    brightness_slider_->set_value(static_cast<float>(brightness_));
    volume_slider_->set_value(static_cast<float>(muted_ ? 0 : volume_));
    syncing_sliders_ = false;
    invalidate();
}

gfx::Rect QuickSettingsView::tile_rect(int32_t idx) const {
    int32_t col = idx % 2;
    int32_t row = idx / 2;
    int32_t tw = (bounds_.w - PAD * 2 - TILE_GAP) / 2;
    int32_t x = bounds_.x + PAD + col * (tw + TILE_GAP);
    int32_t y = bounds_.y + PAD + row * (TILE_H + TILE_GAP);
    return gfx::Rect{x, y, ui::max(1, tw), TILE_H};
}

ui::Size QuickSettingsView::measure(ui::Size available) {
    int32_t w = available.w > 0 ? ui::min(available.w, PANEL_W) : PANEL_W;
    int32_t h = available.h > 0 ? ui::min(available.h, PANEL_H) : PANEL_H;
    measured_size_ = apply_constraints(ui::Size{w, h});
    return measured_size_;
}

void QuickSettingsView::arrange(gfx::Rect bounds) {
    Widget::arrange(bounds);
    int32_t sliders_top = bounds.y + PAD + TILE_H * 2 + TILE_GAP + 18;
    int32_t sx = bounds.x + PAD + 36;
    int32_t sw = ui::max(40, bounds.w - PAD * 2 - 36 - 42);

    brightness_slider_->arrange(gfx::Rect{sx, sliders_top, sw, 28});
    mute_btn_rect_ = gfx::Rect{bounds.x + PAD, sliders_top + 42, 28, 28};
    volume_slider_->arrange(gfx::Rect{sx, sliders_top + 42, sw, 28});

    footer_rect_ = gfx::Rect{bounds.x, bounds.y + bounds.h - FOOTER_H, bounds.w, FOOTER_H};
    settings_btn_rect_ =
        gfx::Rect{footer_rect_.x + footer_rect_.w - PAD - 32, footer_rect_.y + 5, 32, 32};
}

void QuickSettingsView::paint(ui::PaintContext &ctx) {
    const ui::ThemeTokens &th = ui::active_theme();
    const ui::WidgetPalette &pal = ui::active_palette();
    bool dark = (th.mode == ui::ThemeMode::Dark);
    bool hc = (th.mode == ui::ThemeMode::HighContrast);

    gfx::Color panel_bg = hc ? pal.window_bg
                             : (dark ? gfx::Color::rgb(30, 34, 44) : gfx::Color::rgb(244, 247, 253));
    gfx::Color border =
        hc ? pal.ctrl_border_strong
           : (dark ? gfx::Color::rgb(64, 72, 86) : gfx::Color::rgb(206, 216, 230));
    gfx::Color footer_bg = hc ? pal.surface_bg
                              : (dark ? gfx::Color::rgb(24, 28, 36) : gfx::Color::rgb(233, 239, 249));
    gfx::Color tile_off =
        hc ? pal.surface_bg : (dark ? gfx::Color::rgb(44, 50, 64) : gfx::Color::rgb(255, 255, 255));
    gfx::Color hover_bg =
        hc ? pal.ctrl_hover
           : (dark ? gfx::Color::rgba(255, 255, 255, 22) : gfx::Color::rgba(0, 0, 0, 12));

    ctx.fill_rounded_rect(bounds_, 10, panel_bg);
    ctx.stroke_rounded_rect(bounds_, 10, 1, border);

    const gfx::Font *body_font = ui::fonts().get(ui::FontRole::SemiBold, 13, ctx.scale_120());
    const gfx::Font *cap_font = ui::fonts().get_style(ui::TextStyle::Caption, ctx.scale_120());

    struct TileSpec {
        const char *icon;
        const char *title;
        ui::String sub;
        bool active;
    };
    TileSpec tiles[4];
    tiles[0] = {"network", ui::tr("qs.network"),
                net_.online ? (!net_.primary_iface.empty() ? net_.primary_iface : ui::String(ui::tr("qs.online")))
                            : ui::String(ui::tr("qs.offline")),
                net_.online};
    tiles[1] = {"moon", ui::tr("qs.dark_mode"),
                ui::String(theme_mode_ == ui::ThemeMode::Dark ? ui::tr("common.on")
                                                              : ui::tr("common.off")),
                theme_mode_ == ui::ThemeMode::Dark};
    tiles[2] = {"bell", ui::tr("notify.dnd"),
                ui::String(dnd_ ? ui::tr("common.on") : ui::tr("common.off")), dnd_};
    tiles[3] = {"accessibility", ui::tr("theme.high_contrast"),
                ui::String(theme_mode_ == ui::ThemeMode::HighContrast ? ui::tr("common.on")
                                                                      : ui::tr("common.off")),
                theme_mode_ == ui::ThemeMode::HighContrast};

    for (int32_t i = 0; i < 4; i++) {
        gfx::Rect r = tile_rect(i);
        gfx::Color bg = tiles[i].active ? pal.accent : tile_off;
        gfx::Color fg = tiles[i].active ? pal.text_on_accent : pal.text_primary;
        gfx::Color fg_sub = tiles[i].active ? pal.text_on_accent : pal.text_secondary;

        ctx.fill_rounded_rect(r, 8, bg);
        if (!tiles[i].active && i == hovered_tile_) {
            ctx.fill_rounded_rect(r, 8, hover_bg);
        }
        ctx.stroke_rounded_rect(r, 8, 1, tiles[i].active ? pal.accent : border);

        ui::icons().draw(ctx, tiles[i].icon, r.x + 12, r.y + (r.h - 20) / 2, 20, fg);
        if (ctx.push_clip(gfx::Rect{r.x + 38, r.y + 8, ui::max(1, r.w - 46), r.h - 16})) {
            if (body_font) {
                ctx.draw_text(*body_font, r.x + 40, r.y + 13, tiles[i].title, fg);
            }
            if (cap_font) {
                ctx.draw_text(*cap_font, r.x + 40, r.y + 34, tiles[i].sub.c_str(), fg_sub);
            }
            ctx.pop_clip();
        }
    }

    /* Brightness & Volume sliders with icons and percentage labels. */
    int32_t sliders_top = bounds_.y + PAD + TILE_H * 2 + TILE_GAP + 18;
    ui::icons().draw(ctx, "sun", bounds_.x + PAD + 4, sliders_top + 4, 20, pal.text_primary);
    if (hovered_mute_) {
        ctx.fill_rounded_rect(mute_btn_rect_, 5, hover_bg);
    }
    ui::icons().draw(ctx, muted_ ? "volume-mute" : "volume", mute_btn_rect_.x + 4,
                     mute_btn_rect_.y + 4, 20, muted_ ? pal.text_secondary : pal.text_primary);

    paint_children(ctx);

    if (cap_font) {
        char pct_buf[16];
        snprintf(pct_buf, sizeof(pct_buf), "%d%%", brightness_);
        ctx.draw_text(*cap_font, bounds_.x + bounds_.w - PAD - 34, sliders_top + 7, pct_buf,
                      pal.text_secondary);
        snprintf(pct_buf, sizeof(pct_buf), "%d%%", muted_ ? 0 : volume_);
        ctx.draw_text(*cap_font, bounds_.x + bounds_.w - PAD - 34, sliders_top + 49, pct_buf,
                      pal.text_secondary);
    }

    /* Footer: battery readout + settings button. */
    ctx.fill_rect(gfx::Rect{footer_rect_.x + 1, footer_rect_.y, footer_rect_.w - 2,
                            footer_rect_.h - 1},
                  footer_bg);
    ctx.fill_rect(gfx::Rect{footer_rect_.x + 1, footer_rect_.y, footer_rect_.w - 2, 1}, border);

    ui::icons().draw(ctx, "battery", footer_rect_.x + PAD, footer_rect_.y + 11, 18,
                     pal.text_primary);
    if (cap_font) {
        ui::String bstr;
        if (bat_.present) {
            bstr = ui::String::format("%s %d%%", ui::tr("qs.battery"), bat_.percent);
            if (!bat_.status_text.empty()) {
                bstr.append(" (");
                bstr.append(bat_.status_text);
                bstr.push_back(')');
            }
        } else {
            bstr = ui::tr("qs.ac_power");
        }
        int32_t lh = ui::phys_to_logical(cap_font->line_height(), ctx.scale_120());
        ctx.draw_text(*cap_font, footer_rect_.x + PAD + 26,
                      footer_rect_.y + (footer_rect_.h - lh) / 2, bstr.c_str(), pal.text_primary);
    }

    if (hovered_settings_) {
        ctx.fill_rounded_rect(settings_btn_rect_, 5, hover_bg);
    }
    ui::icons().draw(ctx, "settings", settings_btn_rect_.x + 7, settings_btn_rect_.y + 7, 18,
                     pal.text_primary);
}

bool QuickSettingsView::on_pointer(const ui::PointerEvent &ev) {
    if (ev.kind == ui::PointerEventKind::Motion) {
        int32_t ht = -1;
        for (int32_t i = 0; i < 4; i++) {
            if (rect_contains(tile_rect(i), ev.x, ev.y)) {
                ht = i;
                break;
            }
        }
        bool hm = rect_contains(mute_btn_rect_, ev.x, ev.y);
        bool hs = rect_contains(settings_btn_rect_, ev.x, ev.y);
        if (ht != hovered_tile_ || hm != hovered_mute_ || hs != hovered_settings_) {
            hovered_tile_ = ht;
            hovered_mute_ = hm;
            hovered_settings_ = hs;
            invalidate();
        }
        return true;
    }
    if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
        for (int32_t i = 0; i < 4; i++) {
            if (rect_contains(tile_rect(i), ev.x, ev.y)) {
                if (i == 0 && on_toggle_network) {
                    on_toggle_network();
                } else if (i == 1 && on_request_theme) {
                    on_request_theme(theme_mode_ == ui::ThemeMode::Dark ? ui::ThemeMode::Light
                                                                        : ui::ThemeMode::Dark);
                } else if (i == 2 && on_toggle_dnd) {
                    on_toggle_dnd(!dnd_);
                } else if (i == 3 && on_request_theme) {
                    on_request_theme(theme_mode_ == ui::ThemeMode::HighContrast
                                         ? ui::ThemeMode::Light
                                         : ui::ThemeMode::HighContrast);
                }
                return true;
            }
        }
        if (rect_contains(mute_btn_rect_, ev.x, ev.y)) {
            if (on_toggle_mute) on_toggle_mute(!muted_);
            return true;
        }
        if (rect_contains(settings_btn_rect_, ev.x, ev.y)) {
            if (on_open_settings) on_open_settings();
            if (on_request_close) on_request_close();
            return true;
        }
    }
    return false;
}

bool QuickSettingsView::on_key(const ui::KeyEvent &ev) {
    if (ev.kind == ui::KeyEventKind::Down && ev.keycode == KEY_ESC) {
        if (on_request_close) on_request_close();
        return true;
    }
    return false;
}

void QuickSettingsView::on_hover_changed(bool hovered) {
    if (!hovered) {
        hovered_tile_ = -1;
        hovered_mute_ = false;
        hovered_settings_ = false;
        invalidate();
    }
}

} // namespace desktop
