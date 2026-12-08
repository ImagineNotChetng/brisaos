#ifndef WINLINUX_DESKTOP_START_MENU_HPP
#define WINLINUX_DESKTOP_START_MENU_HPP

#include "base.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stdint.h>
#include <sys/types.h>

namespace desktop {

struct StartAppEntry {
    ui::String id;
    ui::String label;
    ui::String icon_name;
    ui::String exec_cmd;
    ui::String category;
    bool pinned = false;
};

enum class PowerAction : uint8_t {
    Lock = 0,
    Sleep = 1,
    Restart = 2,
    ShutDown = 3,
};

/* Executes a system power action: Sleep writes "mem\n" to sleep_path; Restart/ShutDown signal
 * init (SIGUSR2/SIGUSR1). Returns true if the request was dispatched cleanly. */
bool execute_power_action(PowerAction action, const char *sleep_path = "/sys/power/state",
                          pid_t init_pid = 1);

/* Windows 11-inspired Start menu: search box, pinned grid, All Apps list, and power popover. */
class StartMenuView : public ui::Widget {
  public:
    static constexpr int32_t PANEL_W = 520;
    static constexpr int32_t PANEL_H = 488;
    static constexpr int32_t PAD_X = 22;
    static constexpr int32_t PAD_TOP = 20;
    static constexpr int32_t SEARCH_H = 36;
    static constexpr int32_t HEADER_H = 32;
    static constexpr int32_t FOOTER_H = 54;
    static constexpr int32_t GRID_COLS = 4;
    static constexpr int32_t TILE_H = 86;
    static constexpr int32_t ROW_H = 44;

    StartMenuView();
    ~StartMenuView() override;

    void set_apps(const ui::Vec<StartAppEntry> &apps);
    void set_username(const char *name);
    const ui::String &username() const { return username_; }

    /* Search query and view-mode controls. */
    void set_search_query(const char *query);
    const ui::String &search_query() const { return search_box_->text(); }
    void set_showing_all(bool all);
    bool showing_all() const { return showing_all_; }
    void set_power_menu_open(bool open);
    bool power_menu_open() const { return power_menu_open_; }

    /* Resets transient UI state and focuses the search bar when Start opens. */
    void reset_state();
    void focus_search();

    size_t visible_entry_count() const { return visible_indices_.size(); }
    const StartAppEntry *visible_entry(size_t idx) const;
    int32_t selected_index() const { return selected_idx_; }

    /* Triggers launch of the currently selected visible entry (returns true if launched). */
    bool launch_selected();

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_wheel(const ui::WheelEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(const ui::String &exec_cmd)> on_launch_app;
    ui::Callback<void(const ui::String &app_id, bool pinned)> on_toggle_pin;
    ui::Callback<void(PowerAction)> on_power_action;
    ui::Callback<void()> on_request_close;

  private:
    void rebuild_visible();
    bool is_list_mode() const;
    int32_t max_scroll_y() const;
    gfx::Rect item_rect_at(size_t vis_idx) const;
    int32_t hit_test_item(int32_t x, int32_t y) const;
    int32_t hit_test_power_item(int32_t x, int32_t y) const;
    void open_item_context_menu(size_t vis_idx, int32_t x, int32_t y);
    void ensure_selected_visible();

    ui::TextBox *search_box_;
    ui::Vec<StartAppEntry> apps_;
    ui::Vec<size_t> visible_indices_;
    ui::String username_;

    gfx::Rect search_row_rect_;
    gfx::Rect mode_btn_rect_;
    gfx::Rect content_rect_;
    gfx::Rect footer_rect_;
    gfx::Rect power_btn_rect_;
    gfx::Rect power_popup_rect_;

    bool showing_all_;
    bool power_menu_open_;
    int32_t scroll_y_;
    int32_t hovered_item_;
    int32_t selected_idx_;
    bool hovered_mode_btn_;
    bool hovered_power_btn_;
    int32_t hovered_power_item_;
    ui::ContextMenu item_menu_;
};

} // namespace desktop

#endif
