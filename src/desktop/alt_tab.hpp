#ifndef WINLINUX_DESKTOP_ALT_TAB_HPP
#define WINLINUX_DESKTOP_ALT_TAB_HPP

#include "app_registry.hpp"
#include "base.hpp"
#include "shell_client.hpp"
#include "widget.hpp"

#include <stdint.h>

namespace desktop {

/* Windows 11-inspired Alt+Tab window switcher overlay sorted by MRU order. */
class AltTabView : public ui::Widget {
  public:
    static constexpr int32_t CARD_W = 148;
    static constexpr int32_t CARD_H = 112;
    static constexpr int32_t CARD_GAP = 12;
    static constexpr int32_t PAD_X = 20;
    static constexpr int32_t PAD_TOP = 18;
    static constexpr int32_t PAD_BOTTOM = 18;
    static constexpr int32_t HEADER_H = 26;
    static constexpr size_t MAX_VISIBLE_CARDS = 4;

    struct SwitchEntry {
        uint32_t toplevel_id = 0;
        ui::String title;
        ui::String app_label;
        ui::String icon_name;
        bool minimized = false;
        uint64_t mru_seq = 0;
    };

    AltTabView();
    ~AltTabView() override;

    /* Populates switcher cards in MRU order and selects next (or previous) window. */
    void begin_session(const ui::Vec<ToplevelInfo> &toplevels, const AppRegistry *registry,
                       bool backwards = false);
    void step(int32_t delta);

    size_t entry_count() const { return entries_.size(); }
    int32_t selected_index() const { return selected_idx_; }
    uint32_t selected_toplevel_id() const;
    const SwitchEntry *entry_at(size_t i) const;

    /* Desired panel dimensions for the current number of entries. */
    ui::Size preferred_panel_size() const;

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(uint32_t toplevel_id)> on_commit;
    ui::Callback<void()> on_cancel;

  private:
    gfx::Rect card_rect(size_t vis_slot) const;
    int32_t hit_test_card(int32_t x, int32_t y) const;
    void sync_scroll_window();

    ui::Vec<SwitchEntry> entries_;
    int32_t selected_idx_;
    int32_t hovered_idx_;
    size_t first_visible_;
};

} // namespace desktop

#endif
