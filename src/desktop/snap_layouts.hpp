#ifndef WINLINUX_DESKTOP_SNAP_LAYOUTS_HPP
#define WINLINUX_DESKTOP_SNAP_LAYOUTS_HPP

#include "base.hpp"
#include "widget.hpp"

#include <stdint.h>

namespace desktop {

/* Windows 11-inspired Snap Layouts flyout shown on hover over a window's Maximize button. */
class SnapLayoutsView : public ui::Widget {
  public:
    static constexpr int32_t PANEL_W = 280;
    static constexpr int32_t PANEL_H = 148;
    static constexpr int32_t PAD = 12;
    static constexpr int32_t GROUP_GAP_X = 12;
    static constexpr int32_t GROUP_GAP_Y = 10;

    struct ZoneTile {
        gfx::Rect rect;
        uint32_t zone = 0; /* zwinlinux_shell_v1_snap_zone */
    };

    SnapLayoutsView();
    ~SnapLayoutsView() override;

    void set_target_toplevel(uint32_t toplevel_id);
    uint32_t target_toplevel() const { return target_id_; }

    size_t tile_count() const { return tiles_.size(); }
    const ZoneTile &tile_at(size_t i) const { return tiles_[i]; }
    int32_t hovered_tile() const { return hovered_tile_; }
    int32_t hit_test_tile(int32_t x, int32_t y) const;

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(uint32_t toplevel_id, uint32_t zone)> on_select_zone;
    ui::Callback<void()> on_request_close;

  private:
    void rebuild_tiles();

    uint32_t target_id_;
    ui::Vec<ZoneTile> tiles_;
    int32_t hovered_tile_;
    bool pointer_entered_;
};

} // namespace desktop

#endif
