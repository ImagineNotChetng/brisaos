#ifndef BRISA_DESKTOP_TASKBAR_HPP
#define BRISA_DESKTOP_TASKBAR_HPP

#include "base.hpp"
#include "shell_client.hpp"
#include "widget.hpp"
#include "widgets.hpp"

#include <stdint.h>
#include <time.h>

namespace desktop {

struct TaskbarAppSpec {
    ui::String id;
    ui::String label;
    ui::String icon_name;
    ui::String app_id;
    ui::String exec_cmd;
};

/* Persists user-pinned taskbar app IDs in a simple one-ID-per-line file. */
class PinStore {
  public:
    bool load_file(const char *path);
    bool save_file(const char *path) const;

    void clear() { ids_.clear(); }
    bool is_pinned(const char *id) const;
    bool pin(const char *id);
    bool unpin(const char *id);
    size_t count() const { return ids_.size(); }
    const ui::String &at(size_t i) const { return ids_[i]; }

  private:
    ui::Vec<ui::String> ids_;
};

/* Windows 11-inspired bottom taskbar: centered dock, running indicators, pinning, clock & tray. */
class TaskbarView : public ui::Widget {
  public:
    static constexpr int32_t BAR_HEIGHT = 48;
    static constexpr int32_t BTN_W = 40;
    static constexpr int32_t BTN_H = 40;
    static constexpr int32_t BTN_GAP = 4;
    static constexpr int32_t SHOW_DESKTOP_W = 10;

    enum class HitZone : uint8_t {
        None = 0,
        Start = 1,
        TaskView = 2,
        AppSlot = 3,
        QuickSettings = 4,
        Notifications = 5,
        Clock = 6,
        ShowDesktop = 7,
    };

    struct DockSlot {
        ui::String app_key;
        ui::String label;
        ui::String icon_name;
        ui::String exec_cmd;
        bool pinned = false;
        bool running = false;
        bool active = false;
        bool minimized = false;
        uint32_t toplevel_id = 0;
        gfx::Rect rect;
    };

    TaskbarView();
    ~TaskbarView() override;

    /* Sets available app metadata used for pinned apps and matching running app_ids. */
    void set_known_apps(const ui::Vec<TaskbarAppSpec> &apps);
    void set_pinned_ids(const ui::Vec<ui::String> &ids);
    bool is_pinned(const char *app_key) const;
    void set_pinned(const char *app_key, bool pinned);

    /* Updates running toplevel list from ShellClient (rebuilds centered dock slots). */
    void sync_toplevels(const ui::Vec<ToplevelInfo> &toplevels);

    /* Sets taskbar UI indicators. */
    void set_start_open(bool open);
    void set_task_view_visible(bool visible);
    void set_task_view_open(bool open);
    void set_quick_settings_open(bool open);
    void set_notifications_open(bool open);
    void set_unread_notifications(int32_t count);
    void set_network_online(bool online);
    void set_volume_muted(bool muted);
    void set_battery_percent(int32_t pct); /* < 0 hides battery icon when AC/absent */

    /* Formats local clock & date text; returns true if the displayed minute/date changed. */
    void set_use_24h(bool use_24h);
    bool use_24h() const { return use_24h_; }
    bool update_clock(time_t now_epoch);
    const ui::String &clock_text() const { return clock_text_; }
    const ui::String &date_text() const { return date_text_; }

    size_t dock_slot_count() const { return slots_.size(); }
    const DockSlot &dock_slot(size_t i) const { return slots_[i]; }
    HitZone hit_test_zone(int32_t x, int32_t y, int32_t *out_slot_index = nullptr) const;

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void()> on_start_clicked;
    ui::Callback<void()> on_task_view_clicked;
    ui::Callback<void(const ui::String &exec_cmd)> on_launch_app;
    ui::Callback<void(uint32_t toplevel_id)> on_activate_window;
    ui::Callback<void(uint32_t toplevel_id)> on_minimize_window;
    ui::Callback<void(uint32_t toplevel_id)> on_close_window;
    ui::Callback<void(const ui::String &app_key, bool pinned)> on_pin_changed;
    ui::Callback<void()> on_quick_settings_clicked;
    ui::Callback<void()> on_notifications_clicked;
    ui::Callback<void()> on_show_desktop_clicked;

  private:
    void rebuild_slots();
    void layout_regions();
    const TaskbarAppSpec *find_spec_by_id(const char *id) const;
    const TaskbarAppSpec *find_spec_by_app_id(const char *app_id) const;
    void open_slot_menu(int32_t slot_idx, int32_t x, int32_t y);

    ui::Vec<TaskbarAppSpec> specs_;
    ui::Vec<ui::String> pinned_ids_;
    ui::Vec<ToplevelInfo> toplevels_;
    ui::Vec<DockSlot> slots_;

    gfx::Rect start_rect_;
    gfx::Rect task_view_rect_;
    gfx::Rect tray_qs_rect_;
    gfx::Rect tray_bell_rect_;
    gfx::Rect tray_clock_rect_;
    gfx::Rect show_desktop_rect_;

    HitZone hovered_zone_;
    int32_t hovered_slot_;
    int32_t kb_index_; /* -1 = none, 0 = Start, 1..N = slots */

    bool start_open_;
    bool show_task_view_btn_;
    bool task_view_open_;
    bool qs_open_;
    bool notif_open_;
    int32_t unread_notifs_;
    bool net_online_;
    bool vol_muted_;
    bool use_24h_;
    int32_t battery_pct_;

    ui::String clock_text_;
    ui::String date_text_;
    ui::ContextMenu slot_menu_;
};

} // namespace desktop

#endif
