#include "shell_client.hpp"

#include <ext-foreign-toplevel-list-v1-client-protocol.h>
#include <string.h>
#include <wayland-client.h>
#include <winlinux-shell-v1-client-protocol.h>

namespace desktop {

namespace {

struct ForeignBindCtx {
    ShellClient *client;
    ForeignToplevelRecord *rec;
};

} // namespace

ShellClient::ShellClient()
    : shell_(nullptr), foreign_list_(nullptr), show_desktop_(false), mru_counter_(1) {}

ShellClient::~ShellClient() {
    reset();
}

void ShellClient::reset() {
    for (size_t i = 0; i < foreign_.size(); i++) {
        if (foreign_[i]) {
            if (foreign_[i]->handle) {
                ext_foreign_toplevel_handle_v1_destroy(foreign_[i]->handle);
            }
            delete foreign_[i];
        }
    }
    foreign_.clear();
    if (foreign_list_) {
        ext_foreign_toplevel_list_v1_destroy(foreign_list_);
        foreign_list_ = nullptr;
    }
    if (shell_) {
        zwinlinux_shell_v1_destroy(shell_);
        shell_ = nullptr;
    }
    toplevels_.clear();
    show_desktop_ = false;
}

void ShellClient::bind_global(struct wl_registry *reg, uint32_t name, const char *iface,
                              uint32_t version) {
    if (!reg || !iface) {
        return;
    }
    if (strcmp(iface, zwinlinux_shell_v1_interface.name) == 0 && !shell_) {
        uint32_t v = version < 1u ? version : 1u;
        shell_ = static_cast<struct zwinlinux_shell_v1 *>(
            wl_registry_bind(reg, name, &zwinlinux_shell_v1_interface, v));
        if (shell_) {
            static struct zwinlinux_shell_v1_listener listener;
            listener.toplevel_state = &ShellClient::cb_toplevel_state;
            listener.toplevel_closed = &ShellClient::cb_toplevel_closed;
            listener.hotkey = &ShellClient::cb_hotkey;
            listener.snap_hover = &ShellClient::cb_snap_hover;
            listener.show_desktop_changed = &ShellClient::cb_show_desktop_changed;
            zwinlinux_shell_v1_add_listener(shell_, &listener, this);
        }
    } else if (strcmp(iface, ext_foreign_toplevel_list_v1_interface.name) == 0 && !foreign_list_) {
        uint32_t v = version < 1u ? version : 1u;
        foreign_list_ = static_cast<struct ext_foreign_toplevel_list_v1 *>(
            wl_registry_bind(reg, name, &ext_foreign_toplevel_list_v1_interface, v));
        if (foreign_list_) {
            static struct ext_foreign_toplevel_list_v1_listener fl;
            fl.toplevel = &ShellClient::cb_foreign_toplevel;
            fl.finished = &ShellClient::cb_foreign_finished;
            ext_foreign_toplevel_list_v1_add_listener(foreign_list_, &fl, this);
        }
    }
}

const ToplevelInfo *ShellClient::find_toplevel(uint32_t id) const {
    for (size_t i = 0; i < toplevels_.size(); i++) {
        if (toplevels_[i].id == id) {
            return &toplevels_[i];
        }
    }
    return nullptr;
}

void ShellClient::activate(uint32_t toplevel_id) {
    if (shell_ && toplevel_id > 0) {
        zwinlinux_shell_v1_activate_toplevel(shell_, toplevel_id);
    }
}

void ShellClient::set_minimized(uint32_t toplevel_id, bool minimized) {
    if (shell_ && toplevel_id > 0) {
        zwinlinux_shell_v1_set_minimized(shell_, toplevel_id, minimized ? 1u : 0u);
    }
}

void ShellClient::set_maximized(uint32_t toplevel_id, bool maximized) {
    if (shell_ && toplevel_id > 0) {
        zwinlinux_shell_v1_set_maximized(shell_, toplevel_id, maximized ? 1u : 0u);
    }
}

void ShellClient::close(uint32_t toplevel_id) {
    if (shell_ && toplevel_id > 0) {
        zwinlinux_shell_v1_close_toplevel(shell_, toplevel_id);
    }
}

void ShellClient::set_show_desktop(bool enabled) {
    if (shell_) {
        zwinlinux_shell_v1_set_show_desktop(shell_, enabled ? 1u : 0u);
    }
}

void ShellClient::snap(uint32_t toplevel_id, uint32_t zone) {
    if (shell_ && toplevel_id > 0) {
        zwinlinux_shell_v1_snap_toplevel(shell_, toplevel_id, zone);
    }
}

void ShellClient::move_to_workspace(uint32_t toplevel_id, uint32_t workspace_id) {
    if (shell_ && toplevel_id > 0) {
        zwinlinux_shell_v1_move_toplevel_workspace(shell_, toplevel_id, workspace_id);
    }
}

/* ---------------- zwinlinux_shell_v1 events ---------------- */

void ShellClient::cb_toplevel_state(void *data, struct zwinlinux_shell_v1 *, uint32_t id,
                                    const char *title, const char *app_id, uint32_t states,
                                    uint32_t output_id, uint32_t workspace_id) {
    auto *self = static_cast<ShellClient *>(data);
    bool activated = (states & ZWINLINUX_SHELL_V1_TOPLEVEL_STATE_FLAG_ACTIVATED) != 0;
    bool minimized = (states & ZWINLINUX_SHELL_V1_TOPLEVEL_STATE_FLAG_MINIMIZED) != 0;
    bool maximized = (states & ZWINLINUX_SHELL_V1_TOPLEVEL_STATE_FLAG_MAXIMIZED) != 0;
    bool fullscreen = (states & ZWINLINUX_SHELL_V1_TOPLEVEL_STATE_FLAG_FULLSCREEN) != 0;

    for (size_t i = 0; i < self->toplevels_.size(); i++) {
        if (self->toplevels_[i].id == id) {
            bool newly_active = activated && !self->toplevels_[i].activated;
            self->toplevels_[i].title = title ? title : "";
            self->toplevels_[i].app_id = app_id ? app_id : "";
            self->toplevels_[i].activated = activated;
            self->toplevels_[i].minimized = minimized;
            self->toplevels_[i].maximized = maximized;
            self->toplevels_[i].fullscreen = fullscreen;
            self->toplevels_[i].output_id = output_id;
            self->toplevels_[i].workspace_id = workspace_id > 0 ? workspace_id : 1u;
            if (newly_active) {
                self->toplevels_[i].mru_seq = self->mru_counter_++;
            }
            if (self->on_toplevels_changed) {
                self->on_toplevels_changed();
            }
            return;
        }
    }

    ToplevelInfo info;
    info.id = id;
    info.title = title ? title : "";
    info.app_id = app_id ? app_id : "";
    info.activated = activated;
    info.minimized = minimized;
    info.maximized = maximized;
    info.fullscreen = fullscreen;
    info.output_id = output_id;
    info.workspace_id = workspace_id > 0 ? workspace_id : 1u;
    info.mru_seq = self->mru_counter_++;
    self->toplevels_.push_back(ui::move(info));
    if (self->on_toplevels_changed) {
        self->on_toplevels_changed();
    }
}

void ShellClient::cb_toplevel_closed(void *data, struct zwinlinux_shell_v1 *, uint32_t id) {
    auto *self = static_cast<ShellClient *>(data);
    for (size_t i = 0; i < self->toplevels_.size(); i++) {
        if (self->toplevels_[i].id == id) {
            self->toplevels_.erase(i);
            if (self->on_toplevels_changed) {
                self->on_toplevels_changed();
            }
            return;
        }
    }
}

void ShellClient::cb_hotkey(void *data, struct zwinlinux_shell_v1 *, uint32_t action,
                            uint32_t modifiers) {
    auto *self = static_cast<ShellClient *>(data);
    if (self->on_hotkey) {
        self->on_hotkey(action, modifiers);
    }
}

void ShellClient::cb_snap_hover(void *data, struct zwinlinux_shell_v1 *, uint32_t toplevel_id,
                                int32_t x, int32_t y, int32_t w, int32_t h, uint32_t active) {
    auto *self = static_cast<ShellClient *>(data);
    if (self->on_snap_hover) {
        self->on_snap_hover(toplevel_id, gfx::Rect{x, y, w, h}, active != 0);
    }
}

void ShellClient::cb_show_desktop_changed(void *data, struct zwinlinux_shell_v1 *,
                                          uint32_t active) {
    auto *self = static_cast<ShellClient *>(data);
    self->show_desktop_ = (active != 0);
    if (self->on_show_desktop_changed) {
        self->on_show_desktop_changed(self->show_desktop_);
    }
}

/* ---------------- ext-foreign-toplevel-list-v1 events ---------------- */

void ShellClient::cb_foreign_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *,
                                      struct ext_foreign_toplevel_handle_v1 *handle) {
    auto *self = static_cast<ShellClient *>(data);
    if (!handle) {
        return;
    }
    auto *rec = new ForeignToplevelRecord();
    if (!rec) {
        ext_foreign_toplevel_handle_v1_destroy(handle);
        return;
    }
    rec->handle = handle;
    if (!self->foreign_.push_back(rec)) {
        delete rec;
        ext_foreign_toplevel_handle_v1_destroy(handle);
        return;
    }
    static struct ext_foreign_toplevel_handle_v1_listener hl;
    hl.closed = &ShellClient::cb_fh_closed;
    hl.done = &ShellClient::cb_fh_done;
    hl.title = &ShellClient::cb_fh_title;
    hl.app_id = &ShellClient::cb_fh_app_id;
    hl.identifier = &ShellClient::cb_fh_identifier;
    ext_foreign_toplevel_handle_v1_add_listener(handle, &hl, self);
}

void ShellClient::cb_foreign_finished(void *, struct ext_foreign_toplevel_list_v1 *) {}

void ShellClient::cb_fh_closed(void *data, struct ext_foreign_toplevel_handle_v1 *handle) {
    auto *self = static_cast<ShellClient *>(data);
    for (size_t i = 0; i < self->foreign_.size(); i++) {
        if (self->foreign_[i] && self->foreign_[i]->handle == handle) {
            ext_foreign_toplevel_handle_v1_destroy(handle);
            delete self->foreign_[i];
            self->foreign_.erase(i);
            return;
        }
    }
}

void ShellClient::cb_fh_done(void *data, struct ext_foreign_toplevel_handle_v1 *handle) {
    auto *self = static_cast<ShellClient *>(data);
    for (size_t i = 0; i < self->foreign_.size(); i++) {
        if (self->foreign_[i] && self->foreign_[i]->handle == handle) {
            self->foreign_[i]->title = self->foreign_[i]->pending_title;
            self->foreign_[i]->app_id = self->foreign_[i]->pending_app_id;
            return;
        }
    }
}

void ShellClient::cb_fh_title(void *data, struct ext_foreign_toplevel_handle_v1 *handle,
                              const char *title) {
    auto *self = static_cast<ShellClient *>(data);
    for (size_t i = 0; i < self->foreign_.size(); i++) {
        if (self->foreign_[i] && self->foreign_[i]->handle == handle) {
            self->foreign_[i]->pending_title = title ? title : "";
            return;
        }
    }
}

void ShellClient::cb_fh_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *handle,
                               const char *app_id) {
    auto *self = static_cast<ShellClient *>(data);
    for (size_t i = 0; i < self->foreign_.size(); i++) {
        if (self->foreign_[i] && self->foreign_[i]->handle == handle) {
            self->foreign_[i]->pending_app_id = app_id ? app_id : "";
            return;
        }
    }
}

void ShellClient::cb_fh_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *handle,
                                   const char *identifier) {
    auto *self = static_cast<ShellClient *>(data);
    for (size_t i = 0; i < self->foreign_.size(); i++) {
        if (self->foreign_[i] && self->foreign_[i]->handle == handle) {
            self->foreign_[i]->identifier = identifier ? identifier : "";
            return;
        }
    }
}

} // namespace desktop
