#ifndef WINLINUX_DESKTOP_DESKTOP_VIEW_HPP
#define WINLINUX_DESKTOP_DESKTOP_VIEW_HPP

#include "base.hpp"
#include "wallpaper.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stdint.h>

namespace desktop {

struct DesktopItem {
    ui::String id;
    ui::String label;
    ui::String icon_name;
    ui::String exec_cmd;
};

/* Background desktop widget: renders the wallpaper and optional launchable desktop icon grid. */
class DesktopView : public ui::Widget {
  public:
    static constexpr int32_t TILE_W = 88;
    static constexpr int32_t TILE_H = 92;
    static constexpr int32_t TILE_GAP_X = 8;
    static constexpr int32_t TILE_GAP_Y = 8;
    static constexpr int32_t GRID_PAD_X = 16;
    static constexpr int32_t GRID_PAD_Y = 16;
    static constexpr int32_t BOTTOM_SAFE_INSET = 56;

    DesktopView();
    ~DesktopView() override;

    Wallpaper &wallpaper() { return wallpaper_; }
    const Wallpaper &wallpaper() const { return wallpaper_; }

    void set_show_icons(bool show);
    bool show_icons() const { return show_icons_; }

    void clear_items();
    void add_item(const DesktopItem &item);
    size_t item_count() const { return items_.size(); }
    const DesktopItem &item_at(size_t index) const { return items_[index]; }

    void set_selected_index(int32_t index);
    int32_t selected_index() const { return selected_idx_; }
    int32_t hovered_index() const { return hovered_idx_; }

    /* Computes logical bounding rect for icon tile index (column-first grid). */
    gfx::Rect tile_rect(size_t index) const;
    int32_t tile_at_point(int32_t x, int32_t y) const;

    /* Refreshes theme-dependent default wallpaper if no custom wallpaper file is set. */
    void on_theme_changed(ui::ThemeMode mode);

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(const DesktopItem &)> on_launch;
    ui::Callback<void(ui::ThemeMode)> on_request_theme;
    ui::Callback<void()> on_desktop_clicked;

  private:
    int32_t rows_per_column() const;
    void open_context_menu(int32_t x, int32_t y);
    void invalidate_tile(int32_t idx);

    Wallpaper wallpaper_;
    ui::Vec<DesktopItem> items_;
    bool show_icons_;
    int32_t selected_idx_;
    int32_t hovered_idx_;
    ui::ContextMenu context_menu_;
};

} // namespace desktop

#endif
