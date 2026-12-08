#ifndef WINLINUX_DESKTOP_TASK_VIEW_HPP
#define WINLINUX_DESKTOP_TASK_VIEW_HPP

#include "app_registry.hpp"
#include "base.hpp"
#include "shell_client.hpp"
#include "widget.hpp"

#include <stdint.h>

struct wl_registry;
struct ext_workspace_manager_v1;
struct ext_workspace_group_handle_v1;
struct ext_workspace_handle_v1;

namespace desktop {

struct WorkspaceInfo {
    uint32_t id = 0;
    ui::String name;
    uint32_t coord = 0;
    bool active = false;
    bool can_activate = true;
    bool can_remove = true;
};

/* Wayland client bridge for ext-workspace-v1 virtual desktops. */
class WorkspaceClient {
  public:
    WorkspaceClient();
    ~WorkspaceClient();

    WorkspaceClient(const WorkspaceClient &) = delete;
    WorkspaceClient &operator=(const WorkspaceClient &) = delete;

    void bind_global(struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version);
    void reset();

    bool available() const { return manager_ != nullptr; }
    bool can_create() const { return group_ != nullptr && can_create_; }
    const ui::Vec<WorkspaceInfo> &workspaces() const { return snapshot_; }
    uint32_t active_workspace_id() const { return active_ws_id_; }
    uint32_t next_workspace_id(uint32_t current_id) const;

    bool activate(uint32_t workspace_id);
    bool create_workspace(const char *name = nullptr);
    bool remove(uint32_t workspace_id);

    ui::Callback<void()> on_changed;

  private:
    struct HandleItem {
        WorkspaceClient *owner = nullptr;
        struct ext_workspace_handle_v1 *handle = nullptr;
        uint32_t id = 0;
        ui::String name;
        uint32_t coord = 0;
        bool active = false;
        bool can_activate = true;
        bool can_remove = true;
        bool removed = false;
    };

    void rebuild_snapshot();
    HandleItem *find_item(uint32_t workspace_id);

    static void cb_mgr_workspace_group(void *data, struct ext_workspace_manager_v1 *mgr,
                                       struct ext_workspace_group_handle_v1 *group);
    static void cb_mgr_workspace(void *data, struct ext_workspace_manager_v1 *mgr,
                                 struct ext_workspace_handle_v1 *ws);
    static void cb_mgr_done(void *data, struct ext_workspace_manager_v1 *mgr);
    static void cb_mgr_finished(void *data, struct ext_workspace_manager_v1 *mgr);

    static void cb_grp_capabilities(void *data, struct ext_workspace_group_handle_v1 *grp,
                                    uint32_t caps);
    static void cb_grp_output_enter(void *data, struct ext_workspace_group_handle_v1 *grp,
                                    struct wl_output *out);
    static void cb_grp_output_leave(void *data, struct ext_workspace_group_handle_v1 *grp,
                                    struct wl_output *out);
    static void cb_grp_ws_enter(void *data, struct ext_workspace_group_handle_v1 *grp,
                                struct ext_workspace_handle_v1 *ws);
    static void cb_grp_ws_leave(void *data, struct ext_workspace_group_handle_v1 *grp,
                                struct ext_workspace_handle_v1 *ws);
    static void cb_grp_removed(void *data, struct ext_workspace_group_handle_v1 *grp);

    static void cb_ws_id(void *data, struct ext_workspace_handle_v1 *ws, const char *id);
    static void cb_ws_name(void *data, struct ext_workspace_handle_v1 *ws, const char *name);
    static void cb_ws_coordinates(void *data, struct ext_workspace_handle_v1 *ws,
                                  struct wl_array *coords);
    static void cb_ws_state(void *data, struct ext_workspace_handle_v1 *ws, uint32_t state);
    static void cb_ws_capabilities(void *data, struct ext_workspace_handle_v1 *ws, uint32_t caps);
    static void cb_ws_removed(void *data, struct ext_workspace_handle_v1 *ws);

    struct ext_workspace_manager_v1 *manager_;
    struct ext_workspace_group_handle_v1 *group_;
    bool can_create_;
    uint32_t fallback_id_seq_;
    uint32_t active_ws_id_;
    ui::Vec<HandleItem *> items_;
    ui::Vec<WorkspaceInfo> snapshot_;
};

/* Windows 11-inspired full-screen Task View overlay: active desktop windows + desktop strip. */
class TaskView : public ui::Widget {
  public:
    static constexpr int32_t STRIP_H = 116;
    static constexpr int32_t WIN_CARD_W = 180;
    static constexpr int32_t WIN_CARD_H = 118;
    static constexpr int32_t DESK_CARD_W = 152;
    static constexpr int32_t DESK_CARD_H = 76;
    static constexpr int32_t NEW_DESK_W = 128;

    struct WindowCard {
        uint32_t toplevel_id = 0;
        ui::String title;
        ui::String icon_name;
        uint32_t workspace_id = 1;
        bool minimized = false;
        gfx::Rect card_rect;
        gfx::Rect close_rect;
        gfx::Rect move_rect;
    };

    struct DesktopCard {
        uint32_t workspace_id = 1;
        ui::String name;
        bool active = false;
        size_t window_count = 0;
        gfx::Rect card_rect;
        gfx::Rect close_rect;
    };

    TaskView();
    ~TaskView() override;

    void sync(const ui::Vec<WorkspaceInfo> &workspaces, const ui::Vec<ToplevelInfo> &toplevels,
              const AppRegistry *registry = nullptr);

    size_t window_card_count() const { return win_cards_.size(); }
    size_t desktop_card_count() const { return desk_cards_.size(); }
    uint32_t active_workspace_id() const { return active_ws_id_; }
    const WindowCard &window_card(size_t i) const { return win_cards_[i]; }
    const DesktopCard &desktop_card(size_t i) const { return desk_cards_[i]; }
    gfx::Rect new_desktop_rect() const { return new_desk_rect_; }

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(uint32_t toplevel_id)> on_activate_window;
    ui::Callback<void(uint32_t toplevel_id)> on_close_window;
    ui::Callback<void(uint32_t toplevel_id, uint32_t target_workspace_id)> on_move_window;
    ui::Callback<void(uint32_t workspace_id)> on_activate_workspace;
    ui::Callback<void(uint32_t workspace_id)> on_remove_workspace;
    ui::Callback<void()> on_create_workspace;
    ui::Callback<void()> on_request_close;

  private:
    void layout_cards();
    uint32_t next_workspace_after(uint32_t ws_id) const;

    uint32_t active_ws_id_;
    ui::String active_ws_name_;
    ui::Vec<WindowCard> win_cards_;
    ui::Vec<DesktopCard> desk_cards_;
    gfx::Rect strip_rect_;
    gfx::Rect new_desk_rect_;
    int32_t hovered_win_;
    int32_t hovered_desk_;
    bool hovered_new_desk_;
};

} // namespace desktop

#endif
