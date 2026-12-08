#include "compositor.hpp"

#include <ext-session-lock-v1-server-protocol.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace comp {

void Compositor::init_session_lock_globals() {
    wl_list_init(&lock_surfaces_);
    active_lock_ = nullptr;
    session_locked_ = false;
    session_lock_manager_global_ =
        wl_global_create(display_, &ext_session_lock_manager_v1_interface, 1, this,
                         &Compositor::bind_session_lock_manager);
}

void Compositor::destroy_session_lock_globals() {
    if (session_lock_manager_global_) {
        wl_global_destroy(session_lock_manager_global_);
        session_lock_manager_global_ = nullptr;
    }
    wl_list_init(&lock_surfaces_);
    active_lock_ = nullptr;
    session_locked_ = false;
}

bool Compositor::is_lock_surface(const SurfaceRecord *surf) const {
    return surf && surf->lock_surface != nullptr;
}

Compositor::SurfaceRecord *Compositor::topmost_lock_surface(const SurfaceRecord *exclude) const {
    LockSurfaceRecord *ls = nullptr;
    wl_list_for_each_reverse(ls, &lock_surfaces_, link) {
        if (ls->surface && ls->surface != exclude && ls->surface->mapped) {
            return ls->surface;
        }
    }
    return nullptr;
}

void Compositor::arrange_lock_surfaces() {
    LockSurfaceRecord *ls = nullptr;
    wl_list_for_each(ls, &lock_surfaces_, link) {
        if (!ls->surface) {
            continue;
        }
        OutputSlot *out = (ls->output && ls->output->active) ? ls->output : first_active_output();
        if (!out) {
            continue;
        }
        ls->surface->x = out->x;
        ls->surface->y = out->y;
        ls->surface->placed = true;
        uint32_t w = static_cast<uint32_t>(out->width > 0 ? out->width : 1);
        uint32_t h = static_cast<uint32_t>(out->height > 0 ? out->height : 1);
        if (ls->resource && (!ls->configure_sent || ls->configured_w != w || ls->configured_h != h)) {
            ls->configured_w = w;
            ls->configured_h = h;
            ls->configure_sent = true;
            uint32_t serial = wl_display_next_serial(display_);
            ext_session_lock_surface_v1_send_configure(ls->resource, serial, w, h);
        }
    }
}

void Compositor::cleanup_surface_lock(SurfaceRecord *surf) {
    if (!surf || !surf->lock_surface) {
        return;
    }
    LockSurfaceRecord *ls = surf->lock_surface;
    surf->lock_surface = nullptr;
    ls->surface = nullptr;
    if (ls->resource) {
        wl_resource_set_user_data(ls->resource, nullptr);
        ls->resource = nullptr;
    }
    wl_list_remove(&ls->link);
    wl_list_init(&ls->link);
    free(ls);
    if (session_locked_) {
        if (keyboard_focus_ == surf) {
            set_keyboard_focus(topmost_lock_surface(surf));
        }
        damage_all();
    }
}

/* ---------------- ext_session_lock_manager_v1 ---------------- */

void Compositor::bind_session_lock_manager(struct wl_client *client, void *data, uint32_t version,
                                           uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t ver = version < 1u ? version : 1u;
    struct wl_resource *res =
        wl_resource_create(client, &ext_session_lock_manager_v1_interface, static_cast<int>(ver),
                           id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct ext_session_lock_manager_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::lock_mgr_destroy;
        impl.lock = &Compositor::lock_mgr_lock;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

void Compositor::lock_mgr_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::lock_mgr_lock(struct wl_client *client, struct wl_resource *resource,
                               uint32_t id) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    if (!self) {
        return;
    }
    int ver = wl_resource_get_version(resource);
    struct wl_resource *lres =
        wl_resource_create(client, &ext_session_lock_v1_interface, ver, id);
    if (!lres) {
        wl_client_post_no_memory(client);
        return;
    }

    auto *rec = static_cast<SessionLockRecord *>(calloc(1, sizeof(SessionLockRecord)));
    if (!rec) {
        wl_resource_destroy(lres);
        wl_client_post_no_memory(client);
        return;
    }
    rec->comp = self;
    rec->resource = lres;
    rec->active = false;
    rec->unlocked = false;

    static struct ext_session_lock_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::session_lock_destroy;
        impl.get_lock_surface = &Compositor::session_lock_get_lock_surface;
        impl.unlock_and_destroy = &Compositor::session_lock_unlock_and_destroy;
        ready = true;
    }
    wl_resource_set_implementation(lres, &impl, rec, &Compositor::on_session_lock_destroy);

    /* If another live lock client currently holds the lock, reject with finished(). */
    if (self->active_lock_ != nullptr) {
        ext_session_lock_v1_send_finished(lres);
        return;
    }

    rec->active = true;
    self->active_lock_ = rec;
    self->session_locked_ = true;
    self->super_tap_pending_ = false;
    self->alt_tab_active_ = false;
    self->cancel_window_grab();
    self->dismiss_all_grabbed_popups();
    self->clear_deco_hover();
    self->set_pointer_focus(nullptr, 0, 0);
    self->set_keyboard_focus(nullptr);
    self->damage_all();

    ext_session_lock_v1_send_locked(lres);
}

/* ---------------- ext_session_lock_v1 ---------------- */

void Compositor::on_session_lock_destroy(struct wl_resource *resource) {
    auto *rec = static_cast<SessionLockRecord *>(wl_resource_get_user_data(resource));
    if (!rec) {
        return;
    }
    Compositor *self = rec->comp;
    if (self) {
        /* Detach all lock surfaces owned by this lock record. */
        LockSurfaceRecord *ls = nullptr;
        LockSurfaceRecord *tmp = nullptr;
        wl_list_for_each_safe(ls, tmp, &self->lock_surfaces_, link) {
            if (ls->lock == rec) {
                ls->lock = nullptr;
                if (ls->surface && ls->surface->lock_surface == ls) {
                    ls->surface->lock_surface = nullptr;
                }
                ls->surface = nullptr;
                if (ls->resource) {
                    wl_resource_set_user_data(ls->resource, nullptr);
                    ls->resource = nullptr;
                }
                wl_list_remove(&ls->link);
                wl_list_init(&ls->link);
                free(ls);
            }
        }

        if (self->active_lock_ == rec) {
            self->active_lock_ = nullptr;
            if (rec->unlocked) {
                self->session_locked_ = false;
                SurfaceRecord *excl = self->topmost_exclusive_layer_surface();
                self->set_keyboard_focus(excl ? excl : self->topmost_mapped_surface());
                self->update_pointer_focus(self->ptr_x_, self->ptr_y_, 0, false);
            } else {
                /* Crash safety per ext-session-lock-v1: remain locked until explicitly unlocked. */
                self->session_locked_ = true;
                self->set_pointer_focus(nullptr, 0, 0);
                self->set_keyboard_focus(nullptr);
            }
            self->damage_all();
        }
    }
    free(rec);
}

void Compositor::session_lock_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::session_lock_unlock_and_destroy(struct wl_client *client,
                                                 struct wl_resource *resource) {
    (void)client;
    auto *rec = static_cast<SessionLockRecord *>(wl_resource_get_user_data(resource));
    if (rec && rec->active) {
        rec->unlocked = true;
    }
    wl_resource_destroy(resource);
}

void Compositor::session_lock_get_lock_surface(struct wl_client *client,
                                               struct wl_resource *resource, uint32_t id,
                                               struct wl_resource *surface_res,
                                               struct wl_resource *output_res) {
    auto *rec = static_cast<SessionLockRecord *>(wl_resource_get_user_data(resource));
    if (!rec || !rec->comp) {
        return;
    }
    Compositor *self = rec->comp;
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(surface_res));
    if (!surf || surf->comp != self) {
        return;
    }
    if (surf->xdg_surface || surf->layer_surface || surf->lock_surface) {
        wl_resource_post_error(resource, EXT_SESSION_LOCK_V1_ERROR_ROLE,
                               "wl_surface already has a role");
        return;
    }
    OutputSlot *out = self->output_from_wl_resource(output_res);
    if (!out) {
        out = self->first_active_output();
    }
    if (!out) {
        return;
    }

    int ver = wl_resource_get_version(resource);
    struct wl_resource *lsres =
        wl_resource_create(client, &ext_session_lock_surface_v1_interface, ver, id);
    if (!lsres) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *ls = static_cast<LockSurfaceRecord *>(calloc(1, sizeof(LockSurfaceRecord)));
    if (!ls) {
        wl_resource_destroy(lsres);
        wl_client_post_no_memory(client);
        return;
    }
    ls->comp = self;
    ls->lock = rec;
    ls->surface = surf;
    ls->output = out;
    ls->resource = lsres;
    surf->lock_surface = ls;
    surf->x = out->x;
    surf->y = out->y;
    surf->placed = true;
    wl_list_insert(self->lock_surfaces_.prev, &ls->link);

    static struct ext_session_lock_surface_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::lock_surface_destroy;
        impl.ack_configure = &Compositor::lock_surface_ack_configure;
        ready = true;
    }
    wl_resource_set_implementation(lsres, &impl, ls, &Compositor::on_lock_surface_destroy);

    uint32_t w = static_cast<uint32_t>(out->width > 0 ? out->width : 1);
    uint32_t h = static_cast<uint32_t>(out->height > 0 ? out->height : 1);
    ls->configured_w = w;
    ls->configured_h = h;
    ls->configure_sent = true;
    uint32_t serial = wl_display_next_serial(self->display_);
    ext_session_lock_surface_v1_send_configure(lsres, serial, w, h);
}

/* ---------------- ext_session_lock_surface_v1 ---------------- */

void Compositor::on_lock_surface_destroy(struct wl_resource *resource) {
    auto *ls = static_cast<LockSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    Compositor *self = ls->comp;
    SurfaceRecord *surf = ls->surface;
    if (surf && surf->lock_surface == ls) {
        surf->lock_surface = nullptr;
    }
    wl_list_remove(&ls->link);
    wl_list_init(&ls->link);
    free(ls);
    if (self && self->session_locked_) {
        if (self->keyboard_focus_ == surf) {
            self->set_keyboard_focus(self->topmost_lock_surface(surf));
        }
        self->damage_all();
    }
}

void Compositor::lock_surface_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::lock_surface_ack_configure(struct wl_client *client, struct wl_resource *resource,
                                            uint32_t serial) {
    (void)client;
    (void)serial;
    auto *ls = static_cast<LockSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (ls) {
        ls->acked = true;
    }
}

} // namespace comp
