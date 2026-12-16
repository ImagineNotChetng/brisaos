#include "compositor.hpp"

#include <ext-foreign-toplevel-list-v1-server-protocol.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <brisa-shell-v1-server-protocol.h>

namespace comp {

void Compositor::init_shell_proto_globals() {
    wl_list_init(&foreign_list_clients_);
    wl_list_init(&foreign_handles_);
    wl_list_init(&shell_clients_);
    show_desktop_active_ = false;
    next_foreign_gen_ = 1;

    foreign_toplevel_list_global_ =
        wl_global_create(display_, &ext_foreign_toplevel_list_v1_interface, 1, this,
                         &Compositor::bind_foreign_toplevel_list);
    brisa_shell_global_ =
        wl_global_create(display_, &zbrisa_shell_v1_interface, 1, this,
                         &Compositor::bind_brisa_shell);
}

void Compositor::destroy_shell_proto_globals() {
    if (brisa_shell_global_) {
        wl_global_destroy(brisa_shell_global_);
        brisa_shell_global_ = nullptr;
    }
    if (foreign_toplevel_list_global_) {
        wl_global_destroy(foreign_toplevel_list_global_);
        foreign_toplevel_list_global_ = nullptr;
    }
    wl_list_init(&foreign_list_clients_);
    wl_list_init(&foreign_handles_);
    wl_list_init(&shell_clients_);
    show_desktop_active_ = false;
}

void Compositor::send_foreign_handle_for(ForeignListClient *lc, SurfaceRecord *surf) {
    if (!lc || lc->stopped || !lc->resource || !surf || !surf->xdg_surface ||
        !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    struct wl_client *client = wl_resource_get_client(lc->resource);
    int ver = wl_resource_get_version(lc->resource);
    struct wl_resource *hres =
        wl_resource_create(client, &ext_foreign_toplevel_handle_v1_interface, ver, 0);
    if (!hres) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *hn = static_cast<ForeignHandleNode *>(calloc(1, sizeof(ForeignHandleNode)));
    if (!hn) {
        wl_resource_destroy(hres);
        wl_client_post_no_memory(client);
        return;
    }
    hn->comp = this;
    hn->list_client = lc;
    hn->surface = surf;
    hn->resource = hres;
    hn->closed = false;
    wl_list_insert(foreign_handles_.prev, &hn->link);

    static struct ext_foreign_toplevel_handle_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::foreign_handle_destroy;
        ready = true;
    }
    wl_resource_set_implementation(hres, &impl, hn, &Compositor::on_foreign_handle_destroy);

    ext_foreign_toplevel_list_v1_send_toplevel(lc->resource, hres);
    char ident[32];
    snprintf(ident, sizeof(ident), "wl-%u-%llu", surf->id,
             static_cast<unsigned long long>(tl->foreign_gen));
    ext_foreign_toplevel_handle_v1_send_identifier(hres, ident);
    ext_foreign_toplevel_handle_v1_send_title(hres, tl->title);
    ext_foreign_toplevel_handle_v1_send_app_id(hres, tl->app_id);
    ext_foreign_toplevel_handle_v1_send_done(hres);
}

void Compositor::send_shell_state_to(struct wl_resource *shell_res, SurfaceRecord *surf) {
    if (!shell_res || !surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    uint32_t flags = 0;
    if (tl->activated) flags |= ZBRISA_SHELL_V1_TOPLEVEL_STATE_FLAG_ACTIVATED;
    if (tl->minimized) flags |= ZBRISA_SHELL_V1_TOPLEVEL_STATE_FLAG_MINIMIZED;
    if (tl->maximized) flags |= ZBRISA_SHELL_V1_TOPLEVEL_STATE_FLAG_MAXIMIZED;
    if (tl->fullscreen) flags |= ZBRISA_SHELL_V1_TOPLEVEL_STATE_FLAG_FULLSCREEN;

    OutputSlot *out = output_for_surface(surf);
    uint32_t out_id = out ? out->id : 0;
    uint32_t ws_id = tl->workspace_id > 0 ? tl->workspace_id : 1u;
    zbrisa_shell_v1_send_toplevel_state(shell_res, surf->id, tl->title, tl->app_id, flags,
                                           out_id, ws_id);
}

void Compositor::notify_shell_toplevel_changed(SurfaceRecord *surf) {
    if (!initialized_ || !surf || !surf->mapped || !surf->xdg_surface ||
        !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (!tl->shell_announced) {
        tl->shell_announced = true;
        tl->foreign_gen = next_foreign_gen_++;
        if (tl->workspace_id == 0) {
            tl->workspace_id = active_workspace_id_ > 0 ? active_workspace_id_ : 1u;
        }
        ForeignListClient *lc = nullptr;
        wl_list_for_each(lc, &foreign_list_clients_, link) {
            send_foreign_handle_for(lc, surf);
        }
    } else {
        ForeignHandleNode *hn = nullptr;
        wl_list_for_each(hn, &foreign_handles_, link) {
            if (hn->surface == surf && !hn->closed && hn->resource) {
                ext_foreign_toplevel_handle_v1_send_title(hn->resource, tl->title);
                ext_foreign_toplevel_handle_v1_send_app_id(hn->resource, tl->app_id);
                ext_foreign_toplevel_handle_v1_send_done(hn->resource);
            }
        }
    }

    ResourceNode *sn = nullptr;
    wl_list_for_each(sn, &shell_clients_, link) {
        send_shell_state_to(sn->resource, surf);
    }
}

void Compositor::notify_shell_toplevel_closed(SurfaceRecord *surf) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel ||
        !surf->xdg_surface->toplevel->shell_announced) {
        return;
    }
    surf->xdg_surface->toplevel->shell_announced = false;

    ForeignHandleNode *hn = nullptr;
    wl_list_for_each(hn, &foreign_handles_, link) {
        if (hn->surface == surf && !hn->closed) {
            hn->closed = true;
            hn->surface = nullptr;
            if (hn->resource) {
                ext_foreign_toplevel_handle_v1_send_closed(hn->resource);
            }
        }
    }

    ResourceNode *sn = nullptr;
    wl_list_for_each(sn, &shell_clients_, link) {
        if (sn->resource) {
            zbrisa_shell_v1_send_toplevel_closed(sn->resource, surf->id);
        }
    }
}

void Compositor::set_show_desktop(bool enable) {
    if (enable) {
        bool hid_any = false;
        SurfaceRecord *surf = nullptr;
        wl_list_for_each(surf, &surfaces_, link) {
            if (!surf->mapped || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
                continue;
            }
            XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
            if (tl->workspace_id != 0 && active_workspace_id_ != 0 &&
                tl->workspace_id != active_workspace_id_) {
                continue;
            }
            if (!tl->minimized) {
                tl->minimized_by_show_desktop = true;
                set_toplevel_minimized(surf, true);
                hid_any = true;
            }
        }
        show_desktop_active_ = hid_any;
    } else {
        /* set_toplevel_minimized(false) raises surf to the tail of surfaces_,
         * so restart from the head to restore every hidden window bottom-to-top. */
        for (;;) {
            SurfaceRecord *next = nullptr;
            SurfaceRecord *surf = nullptr;
            wl_list_for_each(surf, &surfaces_, link) {
                if (!surf->mapped || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
                    continue;
                }
                XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
                if (tl->workspace_id != 0 && active_workspace_id_ != 0 &&
                    tl->workspace_id != active_workspace_id_) {
                    continue;
                }
                if (tl->minimized && tl->minimized_by_show_desktop) {
                    next = surf;
                    break;
                }
            }
            if (!next) {
                break;
            }
            next->xdg_surface->toplevel->minimized_by_show_desktop = false;
            set_toplevel_minimized(next, false);
        }
        show_desktop_active_ = false;
    }

    ResourceNode *sn = nullptr;
    wl_list_for_each(sn, &shell_clients_, link) {
        if (sn->resource) {
            zbrisa_shell_v1_send_show_desktop_changed(sn->resource,
                                                         show_desktop_active_ ? 1u : 0u);
        }
    }
}

void Compositor::broadcast_shell_hotkey(uint32_t action, uint32_t modifiers) {
    ResourceNode *sn = nullptr;
    wl_list_for_each(sn, &shell_clients_, link) {
        if (sn->resource) {
            zbrisa_shell_v1_send_hotkey(sn->resource, action, modifiers);
        }
    }
}

void Compositor::broadcast_shell_snap_hover(uint32_t toplevel_id, int32_t x, int32_t y, int32_t w,
                                            int32_t h, bool active) {
    ResourceNode *sn = nullptr;
    wl_list_for_each(sn, &shell_clients_, link) {
        if (sn->resource) {
            zbrisa_shell_v1_send_snap_hover(sn->resource, toplevel_id, x, y, w, h,
                                               active ? 1u : 0u);
        }
    }
}

/* ---------------- ext-foreign-toplevel-list-v1 callbacks ---------------- */

void Compositor::bind_foreign_toplevel_list(struct wl_client *client, void *data, uint32_t version,
                                            uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t ver = version < 1u ? version : 1u;
    struct wl_resource *res =
        wl_resource_create(client, &ext_foreign_toplevel_list_v1_interface, static_cast<int>(ver),
                           id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *lc = static_cast<ForeignListClient *>(calloc(1, sizeof(ForeignListClient)));
    if (!lc) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    lc->comp = self;
    lc->resource = res;
    lc->stopped = false;
    wl_list_insert(self->foreign_list_clients_.prev, &lc->link);

    static struct ext_foreign_toplevel_list_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.stop = &Compositor::foreign_list_stop;
        impl.destroy = &Compositor::foreign_list_destroy;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, lc, &Compositor::on_foreign_list_destroy);

    /* Send all currently mapped toplevels immediately. */
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &self->surfaces_, link) {
        if (surf->mapped && surf->xdg_surface && surf->xdg_surface->toplevel) {
            if (!surf->xdg_surface->toplevel->shell_announced) {
                surf->xdg_surface->toplevel->shell_announced = true;
                surf->xdg_surface->toplevel->foreign_gen = self->next_foreign_gen_++;
                if (surf->xdg_surface->toplevel->workspace_id == 0) {
                    surf->xdg_surface->toplevel->workspace_id =
                        self->active_workspace_id_ > 0 ? self->active_workspace_id_ : 1u;
                }
            }
            self->send_foreign_handle_for(lc, surf);
        }
    }
}

void Compositor::foreign_list_stop(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    auto *lc = static_cast<ForeignListClient *>(wl_resource_get_user_data(resource));
    if (!lc || lc->stopped) {
        return;
    }
    lc->stopped = true;
    ext_foreign_toplevel_list_v1_send_finished(resource);
}

void Compositor::foreign_list_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_foreign_list_destroy(struct wl_resource *resource) {
    auto *lc = static_cast<ForeignListClient *>(wl_resource_get_user_data(resource));
    if (!lc) {
        return;
    }
    if (lc->comp) {
        ForeignHandleNode *hn = nullptr;
        wl_list_for_each(hn, &lc->comp->foreign_handles_, link) {
            if (hn->list_client == lc) {
                hn->list_client = nullptr;
            }
        }
    }
    wl_list_remove(&lc->link);
    free(lc);
}

void Compositor::foreign_handle_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_foreign_handle_destroy(struct wl_resource *resource) {
    auto *hn = static_cast<ForeignHandleNode *>(wl_resource_get_user_data(resource));
    if (!hn) {
        return;
    }
    wl_list_remove(&hn->link);
    free(hn);
}

/* ---------------- zbrisa_shell_v1 callbacks ---------------- */

void Compositor::bind_brisa_shell(struct wl_client *client, void *data, uint32_t version,
                                     uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t ver = version < 1u ? version : 1u;
    struct wl_resource *res =
        wl_resource_create(client, &zbrisa_shell_v1_interface, static_cast<int>(ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<ResourceNode *>(calloc(1, sizeof(ResourceNode)));
    if (!node) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    node->comp = self;
    node->resource = res;
    wl_list_insert(self->shell_clients_.prev, &node->link);

    static struct zbrisa_shell_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.activate_toplevel = &Compositor::shell_activate_toplevel;
        impl.set_minimized = &Compositor::shell_set_minimized;
        impl.set_maximized = &Compositor::shell_set_maximized;
        impl.close_toplevel = &Compositor::shell_close_toplevel;
        impl.set_show_desktop = &Compositor::shell_set_show_desktop;
        impl.snap_toplevel = &Compositor::shell_snap_toplevel;
        impl.move_toplevel_workspace = &Compositor::shell_move_toplevel_workspace;
        impl.destroy = &Compositor::shell_destroy;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, node, &Compositor::on_resource_node_destroy);

    /* Send snapshot of all currently mapped toplevels and show-desktop state. */
    SurfaceRecord *surf = nullptr;
    wl_list_for_each(surf, &self->surfaces_, link) {
        if (surf->mapped && surf->xdg_surface && surf->xdg_surface->toplevel) {
            if (!surf->xdg_surface->toplevel->shell_announced) {
                surf->xdg_surface->toplevel->shell_announced = true;
                surf->xdg_surface->toplevel->foreign_gen = self->next_foreign_gen_++;
                if (surf->xdg_surface->toplevel->workspace_id == 0) {
                    surf->xdg_surface->toplevel->workspace_id =
                        self->active_workspace_id_ > 0 ? self->active_workspace_id_ : 1u;
                }
            }
            self->send_shell_state_to(res, surf);
        }
    }
    zbrisa_shell_v1_send_show_desktop_changed(res, self->show_desktop_active_ ? 1u : 0u);
}

void Compositor::shell_activate_toplevel(struct wl_client *client, struct wl_resource *resource,
                                         uint32_t toplevel_id) {
    (void)client;
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    Compositor *self = node->comp;
    SurfaceRecord *surf = self->find_surface_by_id(toplevel_id);
    if (!surf || !surf->mapped || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    if (surf->xdg_surface->toplevel->workspace_id > 0 &&
        surf->xdg_surface->toplevel->workspace_id != self->active_workspace_id_) {
        self->activate_workspace(surf->xdg_surface->toplevel->workspace_id);
    }
    if (surf->xdg_surface->toplevel->minimized) {
        surf->xdg_surface->toplevel->minimized_by_show_desktop = false;
        self->set_toplevel_minimized(surf, false);
    } else {
        self->raise_surface(surf);
        self->set_keyboard_focus(surf);
    }
    if (self->show_desktop_active_) {
        self->show_desktop_active_ = false;
        ResourceNode *sn = nullptr;
        wl_list_for_each(sn, &self->shell_clients_, link) {
            if (sn->resource) {
                zbrisa_shell_v1_send_show_desktop_changed(sn->resource, 0u);
            }
        }
    }
}

void Compositor::shell_set_minimized(struct wl_client *client, struct wl_resource *resource,
                                     uint32_t toplevel_id, uint32_t minimized) {
    (void)client;
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    SurfaceRecord *surf = node->comp->find_surface_by_id(toplevel_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    surf->xdg_surface->toplevel->minimized_by_show_desktop = false;
    node->comp->set_toplevel_minimized(surf, minimized != 0);
}

void Compositor::shell_set_maximized(struct wl_client *client, struct wl_resource *resource,
                                     uint32_t toplevel_id, uint32_t maximized) {
    (void)client;
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    SurfaceRecord *surf = node->comp->find_surface_by_id(toplevel_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    node->comp->set_toplevel_maximized(surf, maximized != 0);
}

void Compositor::shell_close_toplevel(struct wl_client *client, struct wl_resource *resource,
                                      uint32_t toplevel_id) {
    (void)client;
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    node->comp->close_surface_by_id(toplevel_id);
}

void Compositor::shell_set_show_desktop(struct wl_client *client, struct wl_resource *resource,
                                        uint32_t enabled) {
    (void)client;
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    node->comp->set_show_desktop(enabled != 0);
}

void Compositor::shell_snap_toplevel(struct wl_client *client, struct wl_resource *resource,
                                     uint32_t toplevel_id, uint32_t zone) {
    (void)client;
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    node->comp->snap_surface_by_id(toplevel_id, zone);
}

void Compositor::shell_move_toplevel_workspace(struct wl_client *client,
                                               struct wl_resource *resource, uint32_t toplevel_id,
                                               uint32_t workspace_id) {
    (void)client;
    auto *node = static_cast<ResourceNode *>(wl_resource_get_user_data(resource));
    if (!node || !node->comp) {
        return;
    }
    node->comp->move_surface_to_workspace(toplevel_id, workspace_id);
}

void Compositor::shell_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

} // namespace comp
