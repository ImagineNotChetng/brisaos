#include "compositor.hpp"

#include <ext-workspace-v1-server-protocol.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace comp {

void Compositor::init_workspace_globals() {
    wl_list_init(&workspace_clients_);
    wl_list_init(&workspace_handles_);
    memset(workspaces_, 0, sizeof(workspaces_));
    workspace_count_ = 1;
    workspaces_[0].id = 1u;
    snprintf(workspaces_[0].name, sizeof(workspaces_[0].name), "Desktop 1");
    active_workspace_id_ = 1u;
    next_workspace_id_ = 2u;

    workspace_manager_global_ =
        wl_global_create(display_, &ext_workspace_manager_v1_interface, 1, this,
                         &Compositor::bind_workspace_manager);
}

void Compositor::destroy_workspace_globals() {
    if (workspace_manager_global_) {
        wl_global_destroy(workspace_manager_global_);
        workspace_manager_global_ = nullptr;
    }
    wl_list_init(&workspace_clients_);
    wl_list_init(&workspace_handles_);
    workspace_count_ = 0;
    active_workspace_id_ = 0;
    next_workspace_id_ = 1u;
}

int Compositor::find_workspace_index(uint32_t workspace_id) const {
    for (size_t i = 0; i < workspace_count_; i++) {
        if (workspaces_[i].id == workspace_id) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void Compositor::send_workspace_handle_for(WorkspaceManagerClient *wc, size_t ws_idx) {
    if (!wc || wc->stopped || !wc->resource || ws_idx >= workspace_count_) {
        return;
    }
    const WorkspaceRecord &ws = workspaces_[ws_idx];
    struct wl_client *client = wl_resource_get_client(wc->resource);
    int ver = wl_resource_get_version(wc->resource);
    struct wl_resource *hres =
        wl_resource_create(client, &ext_workspace_handle_v1_interface, ver, 0);
    if (!hres) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *hn = static_cast<WorkspaceHandleNode *>(calloc(1, sizeof(WorkspaceHandleNode)));
    if (!hn) {
        wl_resource_destroy(hres);
        wl_client_post_no_memory(client);
        return;
    }
    hn->comp = this;
    hn->client = wc;
    hn->workspace_id = ws.id;
    hn->resource = hres;
    hn->removed = false;
    wl_list_insert(workspace_handles_.prev, &hn->link);

    static struct ext_workspace_handle_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::workspace_handle_destroy;
        impl.activate = &Compositor::workspace_handle_activate;
        impl.deactivate = &Compositor::workspace_handle_deactivate;
        impl.assign = &Compositor::workspace_handle_assign;
        impl.remove = &Compositor::workspace_handle_remove;
        ready = true;
    }
    wl_resource_set_implementation(hres, &impl, hn, &Compositor::on_workspace_handle_destroy);

    ext_workspace_manager_v1_send_workspace(wc->resource, hres);

    char id_buf[32];
    snprintf(id_buf, sizeof(id_buf), "%u", ws.id);
    ext_workspace_handle_v1_send_id(hres, id_buf);
    ext_workspace_handle_v1_send_name(hres, ws.name);

    struct wl_array coords;
    wl_array_init(&coords);
    auto *c = static_cast<uint32_t *>(wl_array_add(&coords, sizeof(uint32_t)));
    if (c) {
        *c = static_cast<uint32_t>(ws_idx);
    }
    ext_workspace_handle_v1_send_coordinates(hres, &coords);
    wl_array_release(&coords);

    uint32_t caps = EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_ACTIVATE |
                    EXT_WORKSPACE_HANDLE_V1_WORKSPACE_CAPABILITIES_REMOVE;
    ext_workspace_handle_v1_send_capabilities(hres, caps);

    uint32_t state = (ws.id == active_workspace_id_)
                         ? static_cast<uint32_t>(EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE)
                         : 0u;
    ext_workspace_handle_v1_send_state(hres, state);

    if (wc->group_res) {
        ext_workspace_group_handle_v1_send_workspace_enter(wc->group_res, hres);
    }
}

void Compositor::broadcast_workspace_states() {
    WorkspaceHandleNode *hn = nullptr;
    wl_list_for_each(hn, &workspace_handles_, link) {
        if (hn->removed || !hn->resource || !hn->client || hn->client->stopped) {
            continue;
        }
        int idx = find_workspace_index(hn->workspace_id);
        if (idx < 0) {
            continue;
        }
        struct wl_array coords;
        wl_array_init(&coords);
        auto *c = static_cast<uint32_t *>(wl_array_add(&coords, sizeof(uint32_t)));
        if (c) {
            *c = static_cast<uint32_t>(idx);
        }
        ext_workspace_handle_v1_send_coordinates(hn->resource, &coords);
        wl_array_release(&coords);

        uint32_t state = (hn->workspace_id == active_workspace_id_)
                             ? static_cast<uint32_t>(EXT_WORKSPACE_HANDLE_V1_STATE_ACTIVE)
                             : 0u;
        ext_workspace_handle_v1_send_state(hn->resource, state);
    }

    WorkspaceManagerClient *wc = nullptr;
    wl_list_for_each(wc, &workspace_clients_, link) {
        if (!wc->stopped && wc->resource) {
            ext_workspace_manager_v1_send_done(wc->resource);
        }
    }
}

void Compositor::on_active_workspace_changed() {
    cancel_window_grab();
    dismiss_all_grabbed_popups();
    clear_deco_hover();
    if (!session_locked_) {
        SurfaceRecord *excl = topmost_exclusive_layer_surface();
        set_keyboard_focus(excl ? excl : topmost_mapped_surface());
        update_pointer_focus(ptr_x_, ptr_y_, 0, false);
    }
    damage_all();
}

uint32_t Compositor::create_workspace(const char *name) {
    if (!initialized_ || workspace_count_ >= MAX_WORKSPACES) {
        return 0;
    }
    size_t idx = workspace_count_;
    uint32_t id = next_workspace_id_++;
    workspaces_[idx].id = id;
    if (name && name[0]) {
        snprintf(workspaces_[idx].name, sizeof(workspaces_[idx].name), "%s", name);
    } else {
        snprintf(workspaces_[idx].name, sizeof(workspaces_[idx].name), "Desktop %u", id);
    }
    workspace_count_++;
    active_workspace_id_ = id;

    WorkspaceManagerClient *wc = nullptr;
    wl_list_for_each(wc, &workspace_clients_, link) {
        if (!wc->stopped) {
            send_workspace_handle_for(wc, idx);
        }
    }
    broadcast_workspace_states();
    on_active_workspace_changed();
    return id;
}

bool Compositor::activate_workspace(uint32_t workspace_id) {
    if (!initialized_ || find_workspace_index(workspace_id) < 0) {
        return false;
    }
    if (active_workspace_id_ == workspace_id) {
        return true;
    }
    active_workspace_id_ = workspace_id;
    broadcast_workspace_states();
    on_active_workspace_changed();
    return true;
}

bool Compositor::activate_adjacent_workspace(int delta) {
    if (!initialized_ || workspace_count_ <= 1 || delta == 0) {
        return false;
    }
    int cur = find_workspace_index(active_workspace_id_);
    if (cur < 0) {
        return false;
    }
    int next = cur + delta;
    if (next < 0) {
        next = 0;
    }
    if (next >= static_cast<int>(workspace_count_)) {
        next = static_cast<int>(workspace_count_) - 1;
    }
    if (next == cur) {
        return false;
    }
    return activate_workspace(workspaces_[next].id);
}

bool Compositor::remove_workspace(uint32_t workspace_id) {
    if (!initialized_ || workspace_count_ <= 1) {
        return false;
    }
    int idx = find_workspace_index(workspace_id);
    if (idx < 0) {
        return false;
    }
    uint32_t fallback_id = (idx > 0) ? workspaces_[idx - 1].id : workspaces_[idx + 1].id;

    /* Migrate any windows residing on the removed workspace to the adjacent surviving workspace. */
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &surfaces_, link) {
        if (surf->xdg_surface && surf->xdg_surface->toplevel &&
            surf->xdg_surface->toplevel->workspace_id == workspace_id) {
            surf->xdg_surface->toplevel->workspace_id = fallback_id;
            if (surf->mapped) {
                notify_shell_toplevel_changed(surf);
            }
        }
    }

    for (size_t i = static_cast<size_t>(idx); i + 1 < workspace_count_; i++) {
        workspaces_[i] = workspaces_[i + 1];
    }
    workspace_count_--;
    if (active_workspace_id_ == workspace_id) {
        active_workspace_id_ = fallback_id;
    }

    WorkspaceHandleNode *hn = nullptr;
    wl_list_for_each(hn, &workspace_handles_, link) {
        if (!hn->removed && hn->workspace_id == workspace_id) {
            hn->removed = true;
            if (hn->client && !hn->client->stopped && hn->resource) {
                if (hn->client->group_res) {
                    ext_workspace_group_handle_v1_send_workspace_leave(hn->client->group_res,
                                                                       hn->resource);
                }
                ext_workspace_handle_v1_send_removed(hn->resource);
            }
        }
    }

    broadcast_workspace_states();
    on_active_workspace_changed();
    return true;
}

bool Compositor::move_surface_to_workspace(uint32_t surface_id, uint32_t workspace_id) {
    if (!initialized_ || find_workspace_index(workspace_id) < 0) {
        return false;
    }
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return false;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (tl->workspace_id == workspace_id) {
        return true;
    }
    tl->workspace_id = workspace_id;
    if (surf->mapped) {
        notify_shell_toplevel_changed(surf);
    }
    if (grab_.surface == surf) {
        cancel_window_grab();
    }
    if (keyboard_focus_ == surf && workspace_id != active_workspace_id_) {
        SurfaceRecord *excl = topmost_exclusive_layer_surface();
        set_keyboard_focus(excl ? excl : topmost_mapped_surface(surf));
    }
    if (!session_locked_) {
        update_pointer_focus(ptr_x_, ptr_y_, 0, false);
    }
    damage_all();
    return true;
}

uint32_t Compositor::surface_workspace_id(uint32_t surface_id) const {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return 0;
    }
    return surf->xdg_surface->toplevel->workspace_id;
}

/* ---------------- ext_workspace_manager_v1 callbacks ---------------- */

void Compositor::bind_workspace_manager(struct wl_client *client, void *data, uint32_t version,
                                        uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t ver = version < 1u ? version : 1u;
    struct wl_resource *res =
        wl_resource_create(client, &ext_workspace_manager_v1_interface, static_cast<int>(ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *wc = static_cast<WorkspaceManagerClient *>(calloc(1, sizeof(WorkspaceManagerClient)));
    if (!wc) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    wc->comp = self;
    wc->resource = res;
    wc->group_res = nullptr;
    wc->stopped = false;
    wl_list_insert(self->workspace_clients_.prev, &wc->link);

    static struct ext_workspace_manager_v1_interface mgr_impl;
    static bool mgr_ready = false;
    if (!mgr_ready) {
        memset(&mgr_impl, 0, sizeof(mgr_impl));
        mgr_impl.commit = &Compositor::workspace_manager_commit;
        mgr_impl.stop = &Compositor::workspace_manager_stop;
        mgr_ready = true;
    }
    wl_resource_set_implementation(res, &mgr_impl, wc, &Compositor::on_workspace_manager_destroy);

    /* Create the single shared workspace group spanning all active outputs. */
    struct wl_resource *gres =
        wl_resource_create(client, &ext_workspace_group_handle_v1_interface, static_cast<int>(ver),
                           0);
    if (gres) {
        static struct ext_workspace_group_handle_v1_interface grp_impl;
        static bool grp_ready = false;
        if (!grp_ready) {
            memset(&grp_impl, 0, sizeof(grp_impl));
            grp_impl.create_workspace = &Compositor::workspace_group_create_workspace;
            grp_impl.destroy = &Compositor::workspace_group_destroy;
            grp_ready = true;
        }
        wc->group_res = gres;
        wl_resource_set_implementation(gres, &grp_impl, wc,
                                       &Compositor::on_workspace_group_destroy);
        ext_workspace_manager_v1_send_workspace_group(res, gres);
        ext_workspace_group_handle_v1_send_capabilities(
            gres, EXT_WORKSPACE_GROUP_HANDLE_V1_GROUP_CAPABILITIES_CREATE_WORKSPACE);

        for (size_t oi = 0; oi < MAX_OUTPUTS; oi++) {
            if (!self->outputs_[oi].active) {
                continue;
            }
            OutputResourceNode *on = nullptr;
            wl_list_for_each(on, &self->outputs_[oi].clients, link) {
                if (on->resource && wl_resource_get_client(on->resource) == client) {
                    ext_workspace_group_handle_v1_send_output_enter(gres, on->resource);
                }
            }
        }
    }

    for (size_t i = 0; i < self->workspace_count_; i++) {
        self->send_workspace_handle_for(wc, i);
    }
    ext_workspace_manager_v1_send_done(res);
}

void Compositor::on_workspace_manager_destroy(struct wl_resource *resource) {
    auto *wc = static_cast<WorkspaceManagerClient *>(wl_resource_get_user_data(resource));
    if (!wc) {
        return;
    }
    if (wc->group_res) {
        wl_resource_set_user_data(wc->group_res, nullptr);
        wc->group_res = nullptr;
    }
    if (wc->comp) {
        WorkspaceHandleNode *hn = nullptr;
        wl_list_for_each(hn, &wc->comp->workspace_handles_, link) {
            if (hn->client == wc) {
                hn->client = nullptr;
            }
        }
    }
    wl_list_remove(&wc->link);
    free(wc);
}

void Compositor::workspace_manager_commit(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    auto *wc = static_cast<WorkspaceManagerClient *>(wl_resource_get_user_data(resource));
    if (!wc || wc->stopped || !wc->comp) {
        return;
    }
    Compositor *self = wc->comp;
    bool do_create = wc->pending_create;
    char cname[64];
    memcpy(cname, wc->pending_create_name, sizeof(cname));
    uint32_t act_id = wc->pending_activate_id;
    uint32_t rem_id = wc->pending_remove_id;

    wc->pending_create = false;
    wc->pending_create_name[0] = '\0';
    wc->pending_activate_id = 0;
    wc->pending_remove_id = 0;

    if (do_create) {
        self->create_workspace(cname[0] ? cname : nullptr);
    }
    if (rem_id != 0) {
        self->remove_workspace(rem_id);
    }
    if (act_id != 0) {
        self->activate_workspace(act_id);
    }
}

void Compositor::workspace_manager_stop(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    auto *wc = static_cast<WorkspaceManagerClient *>(wl_resource_get_user_data(resource));
    if (!wc || wc->stopped) {
        return;
    }
    wc->stopped = true;
    ext_workspace_manager_v1_send_finished(resource);
    wl_resource_destroy(resource);
}

void Compositor::on_workspace_group_destroy(struct wl_resource *resource) {
    auto *wc = static_cast<WorkspaceManagerClient *>(wl_resource_get_user_data(resource));
    if (wc && wc->group_res == resource) {
        wc->group_res = nullptr;
    }
}

void Compositor::workspace_group_create_workspace(struct wl_client *client,
                                                  struct wl_resource *resource, const char *name) {
    (void)client;
    auto *wc = static_cast<WorkspaceManagerClient *>(wl_resource_get_user_data(resource));
    if (!wc || wc->stopped) {
        return;
    }
    wc->pending_create = true;
    snprintf(wc->pending_create_name, sizeof(wc->pending_create_name), "%s", name ? name : "");
}

void Compositor::workspace_group_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_workspace_handle_destroy(struct wl_resource *resource) {
    auto *hn = static_cast<WorkspaceHandleNode *>(wl_resource_get_user_data(resource));
    if (!hn) {
        return;
    }
    wl_list_remove(&hn->link);
    free(hn);
}

void Compositor::workspace_handle_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::workspace_handle_activate(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    auto *hn = static_cast<WorkspaceHandleNode *>(wl_resource_get_user_data(resource));
    if (!hn || hn->removed || !hn->client || hn->client->stopped) {
        return;
    }
    hn->client->pending_activate_id = hn->workspace_id;
}

void Compositor::workspace_handle_deactivate(struct wl_client *client,
                                             struct wl_resource *resource) {
    (void)client;
    (void)resource;
}

void Compositor::workspace_handle_assign(struct wl_client *client, struct wl_resource *resource,
                                         struct wl_resource *group_res) {
    (void)client;
    (void)resource;
    (void)group_res;
}

void Compositor::workspace_handle_remove(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    auto *hn = static_cast<WorkspaceHandleNode *>(wl_resource_get_user_data(resource));
    if (!hn || hn->removed || !hn->client || hn->client->stopped) {
        return;
    }
    hn->client->pending_remove_id = hn->workspace_id;
}

} // namespace comp
