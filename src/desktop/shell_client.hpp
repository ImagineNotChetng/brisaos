#ifndef WINLINUX_DESKTOP_SHELL_CLIENT_HPP
#define WINLINUX_DESKTOP_SHELL_CLIENT_HPP

#include "app.hpp"
#include "base.hpp"

#include <stdint.h>

struct ext_foreign_toplevel_list_v1;
struct ext_foreign_toplevel_handle_v1;
struct zwinlinux_shell_v1;

namespace desktop {

struct ToplevelInfo {
    uint32_t id = 0;
    ui::String title;
    ui::String app_id;
    bool activated = false;
    bool minimized = false;
    bool maximized = false;
    bool fullscreen = false;
    uint32_t output_id = 0;
    uint32_t workspace_id = 1;
    uint64_t mru_seq = 0;
};

struct ForeignToplevelRecord {
    struct ext_foreign_toplevel_handle_v1 *handle = nullptr;
    ui::String identifier;
    ui::String title;
    ui::String app_id;
    ui::String pending_title;
    ui::String pending_app_id;
    bool closed = false;
};

/* Wayland client bridge for zwinlinux_shell_v1 and ext_foreign_toplevel_list_v1. */
class ShellClient {
  public:
    ShellClient();
    ~ShellClient();

    ShellClient(const ShellClient &) = delete;
    ShellClient &operator=(const ShellClient &) = delete;

    /* Handles a Wayland registry global announcement (call from App::on_registry_global_ext). */
    void bind_global(struct wl_registry *reg, uint32_t name, const char *iface, uint32_t version);
    void reset();

    bool bound() const { return shell_ != nullptr; }
    bool has_foreign_list() const { return foreign_list_ != nullptr; }
    bool show_desktop_active() const { return show_desktop_; }

    const ui::Vec<ToplevelInfo> &toplevels() const { return toplevels_; }
    const ToplevelInfo *find_toplevel(uint32_t id) const;
    size_t foreign_toplevel_count() const { return foreign_.size(); }

    void activate(uint32_t toplevel_id);
    void set_minimized(uint32_t toplevel_id, bool minimized);
    void set_maximized(uint32_t toplevel_id, bool maximized);
    void close(uint32_t toplevel_id);
    void set_show_desktop(bool enabled);
    void snap(uint32_t toplevel_id, uint32_t zone);
    void move_to_workspace(uint32_t toplevel_id, uint32_t workspace_id);

    ui::Callback<void()> on_toplevels_changed;
    ui::Callback<void(uint32_t action, uint32_t modifiers)> on_hotkey;
    ui::Callback<void(uint32_t toplevel_id, gfx::Rect btn_rect, bool active)> on_snap_hover;
    ui::Callback<void(bool active)> on_show_desktop_changed;

  private:
    static void cb_toplevel_state(void *data, struct zwinlinux_shell_v1 *sh, uint32_t id,
                                  const char *title, const char *app_id, uint32_t states,
                                  uint32_t output_id, uint32_t workspace_id);
    static void cb_toplevel_closed(void *data, struct zwinlinux_shell_v1 *sh, uint32_t id);
    static void cb_hotkey(void *data, struct zwinlinux_shell_v1 *sh, uint32_t action,
                          uint32_t modifiers);
    static void cb_snap_hover(void *data, struct zwinlinux_shell_v1 *sh, uint32_t toplevel_id,
                              int32_t x, int32_t y, int32_t w, int32_t h, uint32_t active);
    static void cb_show_desktop_changed(void *data, struct zwinlinux_shell_v1 *sh, uint32_t active);

    static void cb_foreign_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *list,
                                    struct ext_foreign_toplevel_handle_v1 *handle);
    static void cb_foreign_finished(void *data, struct ext_foreign_toplevel_list_v1 *list);
    static void cb_fh_closed(void *data, struct ext_foreign_toplevel_handle_v1 *handle);
    static void cb_fh_done(void *data, struct ext_foreign_toplevel_handle_v1 *handle);
    static void cb_fh_title(void *data, struct ext_foreign_toplevel_handle_v1 *handle,
                            const char *title);
    static void cb_fh_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *handle,
                             const char *app_id);
    static void cb_fh_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *handle,
                                 const char *identifier);

    struct zwinlinux_shell_v1 *shell_;
    struct ext_foreign_toplevel_list_v1 *foreign_list_;
    ui::Vec<ToplevelInfo> toplevels_;
    ui::Vec<ForeignToplevelRecord *> foreign_;
    bool show_desktop_;
    uint64_t mru_counter_;
};

} // namespace desktop

#endif
