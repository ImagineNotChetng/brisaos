#include "compositor.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr-layer-shell-unstable-v1-server-protocol.h>

namespace comp {

namespace {

constexpr uint32_t ANCHOR_ALL_MASK =
    ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;

constexpr uint32_t ANCHOR_HORIZ =
    ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
constexpr uint32_t ANCHOR_VERT =
    ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;

/* Applies exclusive-zone shrinkage to usable output work area along a single anchored edge. */
void apply_exclusive_zone(gfx::Rect *usable, uint32_t anchor, int32_t zone, int32_t m_top,
                          int32_t m_right, int32_t m_bottom, int32_t m_left) {
    if (!usable || zone <= 0) {
        return;
    }
    bool top = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) != 0;
    bool bottom = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) != 0;
    bool left = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) != 0;
    bool right = (anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT) != 0;

    /* Per wlr-layer-shell spec: exclusive zone only shrinks when anchored to a single edge
     * (or that edge plus both perpendicular edges). */
    if (top && !bottom && (!left == !right)) {
        int32_t cut = zone + (m_top > 0 ? m_top : 0);
        if (cut > usable->h - 1) cut = usable->h - 1;
        if (cut > 0) {
            usable->y += cut;
            usable->h -= cut;
        }
    } else if (bottom && !top && (!left == !right)) {
        int32_t cut = zone + (m_bottom > 0 ? m_bottom : 0);
        if (cut > usable->h - 1) cut = usable->h - 1;
        if (cut > 0) {
            usable->h -= cut;
        }
    } else if (left && !right && (!top == !bottom)) {
        int32_t cut = zone + (m_left > 0 ? m_left : 0);
        if (cut > usable->w - 1) cut = usable->w - 1;
        if (cut > 0) {
            usable->x += cut;
            usable->w -= cut;
        }
    } else if (right && !left && (!top == !bottom)) {
        int32_t cut = zone + (m_right > 0 ? m_right : 0);
        if (cut > usable->w - 1) cut = usable->w - 1;
        if (cut > 0) {
            usable->w -= cut;
        }
    }
}

void compute_layer_geometry(const gfx::Rect &bounds, uint32_t anchor, uint32_t desired_w,
                            uint32_t desired_h, int32_t m_top, int32_t m_right, int32_t m_bottom,
                            int32_t m_left, int32_t *out_x, int32_t *out_y, uint32_t *out_w,
                            uint32_t *out_h) {
    bool h_both = (anchor & ANCHOR_HORIZ) == ANCHOR_HORIZ;
    bool v_both = (anchor & ANCHOR_VERT) == ANCHOR_VERT;

    int32_t w = static_cast<int32_t>(desired_w);
    if (w <= 0) {
        w = h_both ? (bounds.w - m_left - m_right) : bounds.w;
    }
    if (w < 1) {
        w = 1;
    }

    int32_t h = static_cast<int32_t>(desired_h);
    if (h <= 0) {
        h = v_both ? (bounds.h - m_top - m_bottom) : bounds.h;
    }
    if (h < 1) {
        h = 1;
    }

    int32_t x = bounds.x;
    if (h_both) {
        if (desired_w == 0) {
            x = bounds.x + m_left;
        } else {
            x = bounds.x + (bounds.w - w) / 2;
        }
    } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT) != 0) {
        x = bounds.x + m_left;
    } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT) != 0) {
        x = bounds.x + bounds.w - w - m_right;
    } else {
        x = bounds.x + (bounds.w - w) / 2;
    }

    int32_t y = bounds.y;
    if (v_both) {
        if (desired_h == 0) {
            y = bounds.y + m_top;
        } else {
            y = bounds.y + (bounds.h - h) / 2;
        }
    } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP) != 0) {
        y = bounds.y + m_top;
    } else if ((anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM) != 0) {
        y = bounds.y + bounds.h - h - m_bottom;
    } else {
        y = bounds.y + (bounds.h - h) / 2;
    }

    *out_x = x;
    *out_y = y;
    *out_w = static_cast<uint32_t>(w);
    *out_h = static_cast<uint32_t>(h);
}

} // namespace

void Compositor::init_layer_shell_globals() {
    wl_list_init(&layer_surfaces_);
    layer_shell_global_ = wl_global_create(display_, &zwlr_layer_shell_v1_interface, 4, this,
                                           &Compositor::bind_layer_shell);
}

void Compositor::destroy_layer_shell_globals() {
    if (layer_shell_global_) {
        wl_global_destroy(layer_shell_global_);
        layer_shell_global_ = nullptr;
    }
    wl_list_init(&layer_surfaces_);
}

bool Compositor::is_layer_surface(const SurfaceRecord *surf) const {
    return surf && surf->layer_surface != nullptr;
}

int Compositor::surface_stack_band(const SurfaceRecord *surf) const {
    if (!surf) {
        return 2;
    }
    if (surf->lock_surface) {
        return 5;
    }
    if (surf->layer_surface) {
        switch (surf->layer_surface->layer) {
        case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
            return 0;
        case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
            return 1;
        case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
            return 3;
        case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
            return 5;
        default:
            return 3;
        }
    }
    if (surf->xdg_surface && surf->xdg_surface->popup) {
        const XdgPopupRecord *pop = surf->xdg_surface->popup;
        if (pop->layer_parent && pop->layer_parent->surface) {
            return surface_stack_band(pop->layer_parent->surface);
        }
        const SurfaceRecord *root = popup_root_ancestor(surf);
        if (root && root != surf) {
            return surface_stack_band(root);
        }
    }
    if (surf->xdg_surface && surf->xdg_surface->toplevel &&
        surf->xdg_surface->toplevel->fullscreen) {
        return 4;
    }
    return 2;
}

gfx::Rect Compositor::output_work_area_rect(const OutputSlot *slot) const {
    if (!slot || !slot->active || slot->width <= 0 || slot->height <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (slot->work_area.w > 0 && slot->work_area.h > 0) {
        return slot->work_area;
    }
    return output_slot_rect(slot);
}

gfx::Rect Compositor::output_work_area(uint32_t output_id) const {
    const OutputSlot *slot =
        output_id != 0 ? find_output_by_id(output_id) : first_active_output();
    return output_work_area_rect(slot);
}

Compositor::SurfaceRecord *
Compositor::topmost_exclusive_layer_surface(const SurfaceRecord *exclude) const {
    const int bands[2] = {5, 3};
    for (int bi = 0; bi < 2; bi++) {
        int band = bands[bi];
        SurfaceRecord *surf = nullptr;
        wl_list_for_each_reverse(surf, &surfaces_, link) {
            if (surf == exclude || !is_surface_visible(surf) || !surf->layer_surface) {
                continue;
            }
            if (surface_stack_band(surf) != band) {
                continue;
            }
            if (surf->layer_surface->kb_interactivity ==
                ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
                return surf;
            }
        }
    }
    return nullptr;
}

void Compositor::arrange_layer_surfaces(OutputSlot *slot) {
    if (!slot || !slot->active) {
        return;
    }
    gfx::Rect full = output_slot_rect(slot);
    gfx::Rect usable = full;
    gfx::Rect old_work = slot->work_area;

    /* Pass 1: position and reserve space for mapped exclusive_zone > 0 layer surfaces. */
    for (int pass = 0; pass < 2; pass++) {
        LayerSurfaceRecord *ls = nullptr;
        wl_list_for_each(ls, &layer_surfaces_, link) {
            if (ls->closed || !ls->surface) {
                continue;
            }
            OutputSlot *target = (ls->output && ls->output->active) ? ls->output
                                                                    : first_active_output();
            if (target != slot) {
                continue;
            }
            bool is_excl = (ls->exclusive_zone > 0);
            if ((pass == 0 && !is_excl) || (pass == 1 && is_excl)) {
                continue;
            }

            gfx::Rect bounds = (ls->exclusive_zone == -1) ? full : usable;
            int32_t x = 0;
            int32_t y = 0;
            uint32_t w = 0;
            uint32_t h = 0;
            compute_layer_geometry(bounds, ls->anchor, ls->desired_w, ls->desired_h,
                                   ls->margin_top, ls->margin_right, ls->margin_bottom,
                                   ls->margin_left, &x, &y, &w, &h);

            if (pass == 0 && ls->surface->mapped) {
                apply_exclusive_zone(&usable, ls->anchor, ls->exclusive_zone, ls->margin_top,
                                     ls->margin_right, ls->margin_bottom, ls->margin_left);
            }

            bool pos_changed = (!ls->surface->placed || ls->surface->x != x || ls->surface->y != y);
            gfx::Rect old_rect = surface_rect(ls->surface);
            ls->configured_x = x;
            ls->configured_y = y;
            ls->surface->x = x;
            ls->surface->y = y;
            ls->surface->placed = true;
            if (pos_changed && is_surface_visible(ls->surface)) {
                add_damage_rect(old_rect);
                add_damage_rect(surface_rect(ls->surface));
                update_surface_outputs(ls->surface);
                sync_child_popups_on_parent_move(ls->surface);
            }

            if (ls->resource && (!ls->initial_configure_sent || ls->configured_w != w ||
                                 ls->configured_h != h)) {
                ls->configured_w = w;
                ls->configured_h = h;
                ls->initial_configure_sent = true;
                uint32_t serial = wl_display_next_serial(display_);
                ls->last_configure_serial = serial;
                zwlr_layer_surface_v1_send_configure(ls->resource, serial, w, h);
            }
        }
    }

    slot->work_area = usable;

    /* If work area changed, re-fit maximized xdg_toplevel windows on this output. */
    if (old_work.x != usable.x || old_work.y != usable.y || old_work.w != usable.w ||
        old_work.h != usable.h) {
        SurfaceRecord *surf = nullptr;
        wl_list_for_each(surf, &surfaces_, link) {
            if (!surf->xdg_surface || !surf->xdg_surface->toplevel ||
                output_for_surface(surf) != slot) {
                continue;
            }
            XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
            if (tl->maximized && !tl->fullscreen) {
                gfx::Rect old_frame = window_frame_rect(surf);
                int32_t top_off = has_ssd(surf) ? SSD_TITLEBAR_HEIGHT : 0;
                int32_t target_w = usable.w > 0 ? usable.w : 1;
                int32_t target_h = usable.h > top_off ? (usable.h - top_off) : 1;
                surf->x = usable.x;
                surf->y = usable.y + top_off;
                add_damage_rect(old_frame);
                add_damage_rect(window_frame_rect(surf));
                send_toplevel_configure(surf, target_w, target_h);
            }
        }
    }
}

void Compositor::arrange_all_layer_surfaces() {
    for (size_t i = 0; i < MAX_OUTPUTS; i++) {
        if (outputs_[i].active) {
            arrange_layer_surfaces(&outputs_[i]);
        }
    }
}

void Compositor::on_layer_surface_commit_pre_buffer(SurfaceRecord *surf) {
    if (!surf || !surf->layer_surface) {
        return;
    }
    LayerSurfaceRecord *ls = surf->layer_surface;
    if (ls->closed) {
        return;
    }

    bool layer_changed = (ls->layer != ls->pending_layer);
    uint32_t prev_kb = ls->kb_interactivity;

    ls->layer = ls->pending_layer;
    ls->anchor = ls->pending_anchor;
    ls->desired_w = ls->pending_desired_w;
    ls->desired_h = ls->pending_desired_h;
    ls->exclusive_zone = ls->pending_exclusive_zone;
    ls->margin_top = ls->pending_margin_top;
    ls->margin_right = ls->pending_margin_right;
    ls->margin_bottom = ls->pending_margin_bottom;
    ls->margin_left = ls->pending_margin_left;
    ls->kb_interactivity = ls->pending_kb_interactivity;

    OutputSlot *target = (ls->output && ls->output->active) ? ls->output : first_active_output();
    if (target) {
        arrange_layer_surfaces(target);
    }

    if (layer_changed && is_surface_visible(surf)) {
        add_damage_rect(surface_rect(surf));
    }

    if (is_surface_visible(surf) && prev_kb != ls->kb_interactivity) {
        if (ls->kb_interactivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE &&
            (ls->layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP ||
             ls->layer == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY)) {
            set_keyboard_focus(surf);
        } else if (ls->kb_interactivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE &&
                   keyboard_focus_ == surf) {
            SurfaceRecord *excl = topmost_exclusive_layer_surface(surf);
            set_keyboard_focus(excl ? excl : topmost_mapped_surface(surf));
        }
    }
}

void Compositor::on_layer_surface_commit_post_buffer(SurfaceRecord *surf) {
    if (!surf || !surf->layer_surface) {
        return;
    }
    LayerSurfaceRecord *ls = surf->layer_surface;
    OutputSlot *target = (ls->output && ls->output->active) ? ls->output : first_active_output();
    if (target) {
        arrange_layer_surfaces(target);
    }
}

void Compositor::cleanup_surface_layer(SurfaceRecord *surf) {
    if (!surf || !surf->layer_surface) {
        return;
    }
    LayerSurfaceRecord *ls = surf->layer_surface;
    OutputSlot *target = (ls->output && ls->output->active) ? ls->output : first_active_output();

    /* Clear any popup pointing to this layer surface as parent. */
    SurfaceRecord *other = nullptr;
    wl_list_for_each(other, &surfaces_, link) {
        if (other->xdg_surface && other->xdg_surface->popup &&
            other->xdg_surface->popup->layer_parent == ls) {
            other->xdg_surface->popup->layer_parent = nullptr;
        }
    }

    ls->surface = nullptr;
    surf->layer_surface = nullptr;
    if (target) {
        arrange_layer_surfaces(target);
    }
}

void Compositor::close_layer_surfaces_for_output(OutputSlot *slot) {
    if (!slot) {
        return;
    }
    LayerSurfaceRecord *ls = nullptr;
    LayerSurfaceRecord *tmp = nullptr;
    wl_list_for_each_safe(ls, tmp, &layer_surfaces_, link) {
        if (ls->output == slot) {
            ls->output = nullptr;
            if (!ls->closed) {
                ls->closed = true;
                if (ls->resource) {
                    zwlr_layer_surface_v1_send_closed(ls->resource);
                }
            }
            if (ls->surface) {
                unmap_surface(ls->surface);
            }
        }
    }
}

/* ---------------- Wayland Protocol Callbacks ---------------- */

void Compositor::bind_layer_shell(struct wl_client *client, void *data, uint32_t version,
                                  uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t ver = version < 4 ? version : 4;
    struct wl_resource *res =
        wl_resource_create(client, &zwlr_layer_shell_v1_interface, static_cast<int>(ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct zwlr_layer_shell_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.get_layer_surface = &Compositor::layer_shell_get_layer_surface;
        impl.destroy = &Compositor::layer_shell_destroy;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

void Compositor::layer_shell_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::layer_shell_get_layer_surface(struct wl_client *client,
                                               struct wl_resource *resource, uint32_t id,
                                               struct wl_resource *surface_res,
                                               struct wl_resource *output_res, uint32_t layer,
                                               const char *ns) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(surface_res));
    if (!self || !surf) {
        return;
    }
    if (layer > ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) {
        wl_resource_post_error(resource, ZWLR_LAYER_SHELL_V1_ERROR_INVALID_LAYER,
                               "invalid layer %u", layer);
        return;
    }
    if (surf->xdg_surface || surf->layer_surface || surf->is_cursor) {
        wl_resource_post_error(resource, ZWLR_LAYER_SHELL_V1_ERROR_ROLE,
                               "wl_surface already has a role");
        return;
    }
    if (surf->mapped || surf->pending_buffer_attached) {
        wl_resource_post_error(resource, ZWLR_LAYER_SHELL_V1_ERROR_ALREADY_CONSTRUCTED,
                               "wl_surface already has a buffer attached or committed");
        return;
    }

    int ver = wl_resource_get_version(resource);
    struct wl_resource *res =
        wl_resource_create(client, &zwlr_layer_surface_v1_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *ls = static_cast<LayerSurfaceRecord *>(calloc(1, sizeof(LayerSurfaceRecord)));
    if (!ls) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    ls->comp = self;
    ls->surface = surf;
    ls->output = output_res ? self->output_from_wl_resource(output_res) : nullptr;
    ls->resource = res;
    ls->pending_layer = layer;
    ls->layer = layer;
    snprintf(ls->ns, sizeof(ls->ns), "%s", ns ? ns : "");
    wl_list_insert(self->layer_surfaces_.prev, &ls->link);
    surf->layer_surface = ls;

    static struct zwlr_layer_surface_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.set_size = &Compositor::layer_surface_set_size;
        impl.set_anchor = &Compositor::layer_surface_set_anchor;
        impl.set_exclusive_zone = &Compositor::layer_surface_set_exclusive_zone;
        impl.set_margin = &Compositor::layer_surface_set_margin;
        impl.set_keyboard_interactivity = &Compositor::layer_surface_set_kb_interactivity;
        impl.get_popup = &Compositor::layer_surface_get_popup;
        impl.ack_configure = &Compositor::layer_surface_ack_configure;
        impl.destroy = &Compositor::layer_surface_destroy;
        impl.set_layer = &Compositor::layer_surface_set_layer;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, ls, &Compositor::on_layer_surface_destroy);
}

void Compositor::layer_surface_set_size(struct wl_client *client, struct wl_resource *resource,
                                        uint32_t width, uint32_t height) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    ls->pending_desired_w = width;
    ls->pending_desired_h = height;
}

void Compositor::layer_surface_set_anchor(struct wl_client *client, struct wl_resource *resource,
                                          uint32_t anchor) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    if ((anchor & ~ANCHOR_ALL_MASK) != 0) {
        wl_resource_post_error(resource, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_ANCHOR,
                               "invalid anchor 0x%x", anchor);
        return;
    }
    ls->pending_anchor = anchor;
}

void Compositor::layer_surface_set_exclusive_zone(struct wl_client *client,
                                                  struct wl_resource *resource, int32_t zone) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    ls->pending_exclusive_zone = zone;
}

void Compositor::layer_surface_set_margin(struct wl_client *client, struct wl_resource *resource,
                                          int32_t top, int32_t right, int32_t bottom,
                                          int32_t left) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    ls->pending_margin_top = top;
    ls->pending_margin_right = right;
    ls->pending_margin_bottom = bottom;
    ls->pending_margin_left = left;
}

void Compositor::layer_surface_set_kb_interactivity(struct wl_client *client,
                                                    struct wl_resource *resource, uint32_t mode) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    if (mode > ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
        wl_resource_post_error(resource, ZWLR_LAYER_SURFACE_V1_ERROR_INVALID_KEYBOARD_INTERACTIVITY,
                               "invalid keyboard interactivity %u", mode);
        return;
    }
    ls->pending_kb_interactivity = mode;
}

void Compositor::layer_surface_get_popup(struct wl_client *client, struct wl_resource *resource,
                                         struct wl_resource *popup_res) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    auto *popup = static_cast<XdgPopupRecord *>(wl_resource_get_user_data(popup_res));
    if (!ls || !popup || popup->parent || popup->layer_parent) {
        return;
    }
    popup->layer_parent = ls;
}

void Compositor::layer_surface_ack_configure(struct wl_client *client, struct wl_resource *resource,
                                             uint32_t serial) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    ls->acked_serial = serial;
    ls->has_acked_configure = true;
}

void Compositor::layer_surface_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::layer_surface_set_layer(struct wl_client *client, struct wl_resource *resource,
                                         uint32_t layer) {
    (void)client;
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    if (layer > ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) {
        wl_resource_post_error(resource, ZWLR_LAYER_SHELL_V1_ERROR_INVALID_LAYER,
                               "invalid layer %u", layer);
        return;
    }
    ls->pending_layer = layer;
}

void Compositor::on_layer_surface_destroy(struct wl_resource *resource) {
    auto *ls = static_cast<LayerSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!ls) {
        return;
    }
    Compositor *self = ls->comp;
    OutputSlot *target =
        (self && ls->output && ls->output->active) ? ls->output
                                                   : (self ? self->first_active_output() : nullptr);
    ls->resource = nullptr;
    wl_list_remove(&ls->link);
    wl_list_init(&ls->link);

    if (ls->surface) {
        SurfaceRecord *surf = ls->surface;
        if (self) {
            self->unmap_surface(surf);
            SurfaceRecord *other = nullptr;
            wl_list_for_each(other, &self->surfaces_, link) {
                if (other->xdg_surface && other->xdg_surface->popup &&
                    other->xdg_surface->popup->layer_parent == ls) {
                    other->xdg_surface->popup->layer_parent = nullptr;
                }
            }
        }
        surf->layer_surface = nullptr;
        ls->surface = nullptr;
    }

    if (self && target) {
        self->arrange_layer_surfaces(target);
    }
    free(ls);
}

} // namespace comp
