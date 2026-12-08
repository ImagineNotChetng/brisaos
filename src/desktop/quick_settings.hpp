#ifndef WINLINUX_DESKTOP_QUICK_SETTINGS_HPP
#define WINLINUX_DESKTOP_QUICK_SETTINGS_HPP

#include "base.hpp"
#include "sys_controls.hpp"
#include "theme.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stdint.h>

namespace desktop {

/* Windows 11-inspired Quick Settings flyout: toggle tiles, brightness & volume sliders, battery. */
class QuickSettingsView : public ui::Widget {
  public:
    static constexpr int32_t PANEL_W = 340;
    static constexpr int32_t PANEL_H = 316;
    static constexpr int32_t PAD = 16;
    static constexpr int32_t TILE_H = 62;
    static constexpr int32_t TILE_GAP = 10;
    static constexpr int32_t FOOTER_H = 42;

    QuickSettingsView();
    ~QuickSettingsView() override;

    void sync_state(const SystemControls &ctrl, ui::ThemeMode theme, bool dnd);

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void()> on_toggle_network;
    ui::Callback<void(ui::ThemeMode)> on_request_theme;
    ui::Callback<void(bool dnd)> on_toggle_dnd;
    ui::Callback<void(int32_t percent)> on_brightness_changed;
    ui::Callback<void(int32_t percent)> on_volume_changed;
    ui::Callback<void(bool muted)> on_toggle_mute;
    ui::Callback<void()> on_open_settings;
    ui::Callback<void()> on_request_close;

  private:
    gfx::Rect tile_rect(int32_t idx) const;

    ui::Slider *brightness_slider_;
    ui::Slider *volume_slider_;
    bool syncing_sliders_;

    NetworkStatus net_;
    BatteryStatus bat_;
    ui::ThemeMode theme_mode_;
    bool dnd_;
    int32_t brightness_;
    int32_t volume_;
    bool muted_;

    gfx::Rect mute_btn_rect_;
    gfx::Rect footer_rect_;
    gfx::Rect settings_btn_rect_;
    int32_t hovered_tile_;
    bool hovered_mute_;
    bool hovered_settings_;
};

} // namespace desktop

#endif
