#include "compositor.hpp"

#include <fractional-scale-v1-server-protocol.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <viewporter-server-protocol.h>
#include <wayland-server-protocol.h>
#include <xdg-decoration-unstable-v1-server-protocol.h>
#include <xdg-output-unstable-v1-server-protocol.h>
#include <xdg-shell-server-protocol.h>

namespace comp {

namespace {

constexpr int32_t MIN_WINDOW_WIDTH = 120;
constexpr int32_t MIN_WINDOW_HEIGHT = 80;

void positioner_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}
void positioner_set_size(struct wl_client *client, struct wl_resource *resource, int32_t w,
                         int32_t h) {
    (void)client;
    auto *p = static_cast<struct xdg_positioner_stub *>(wl_resource_get_user_data(resource));
    (void)p;
    if (w <= 0 || h <= 0) {
        wl_resource_post_error(resource, XDG_POSITIONER_ERROR_INVALID_INPUT,
                               "invalid positioner size");
    }
}
void positioner_set_anchor_rect(struct wl_client *client, struct wl_resource *resource, int32_t x,
                                int32_t y, int32_t w, int32_t h) {
    (void)client;
    (void)x;
    (void)y;
    if (w < 0 || h < 0) {
        wl_resource_post_error(resource, XDG_POSITIONER_ERROR_INVALID_INPUT,
                               "invalid anchor rect");
    }
}
void positioner_set_anchor(struct wl_client *client, struct wl_resource *resource,
                           uint32_t anchor) {
    (void)client;
    (void)resource;
    (void)anchor;
}
void positioner_set_gravity(struct wl_client *client, struct wl_resource *resource,
                            uint32_t gravity) {
    (void)client;
    (void)resource;
    (void)gravity;
}
void positioner_set_constraint(struct wl_client *client, struct wl_resource *resource,
                               uint32_t adj) {
    (void)client;
    (void)resource;
    (void)adj;
}
void positioner_set_offset(struct wl_client *client, struct wl_resource *resource, int32_t x,
                           int32_t y) {
    (void)client;
    (void)resource;
    (void)x;
    (void)y;
}
void positioner_set_reactive(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    (void)resource;
}
void positioner_set_parent_size(struct wl_client *client, struct wl_resource *resource, int32_t w,
                                int32_t h) {
    (void)client;
    (void)resource;
    (void)w;
    (void)h;
}
void positioner_set_parent_configure(struct wl_client *client, struct wl_resource *resource,
                                     uint32_t serial) {
    (void)client;
    (void)resource;
    (void)serial;
}

const struct xdg_positioner_interface *get_positioner_impl() {
    static struct xdg_positioner_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = positioner_destroy;
        impl.set_size = positioner_set_size;
        impl.set_anchor_rect = positioner_set_anchor_rect;
        impl.set_anchor = positioner_set_anchor;
        impl.set_gravity = positioner_set_gravity;
        impl.set_constraint_adjustment = positioner_set_constraint;
        impl.set_offset = positioner_set_offset;
        impl.set_reactive = positioner_set_reactive;
        impl.set_parent_size = positioner_set_parent_size;
        impl.set_parent_configure = positioner_set_parent_configure;
        ready = true;
    }
    return &impl;
}

void on_positioner_destroy(struct wl_resource *resource) {
    free(wl_resource_get_user_data(resource));
}

DecoButton hit_to_deco_button(WindowHit hit) {
    switch (hit) {
    case WindowHit::BtnMinimize:
        return DecoButton::Minimize;
    case WindowHit::BtnMaximize:
        return DecoButton::Maximize;
    case WindowHit::BtnClose:
        return DecoButton::Close;
    default:
        return DecoButton::None;
    }
}

void append_state(struct wl_array *arr, uint32_t state) {
    auto *p = static_cast<uint32_t *>(wl_array_add(arr, sizeof(uint32_t)));
    if (p) {
        *p = state;
    }
}

} // namespace

void Compositor::init_xdg_globals() {
    decorations_.init();
    xdg_wm_base_global_ =
        wl_global_create(display_, &xdg_wm_base_interface, 6, this, &Compositor::bind_xdg_wm_base);
    decoration_manager_global_ =
        wl_global_create(display_, &zxdg_decoration_manager_v1_interface, 1, this,
                         &Compositor::bind_decoration_manager);
    xdg_output_manager_global_ =
        wl_global_create(display_, &zxdg_output_manager_v1_interface, 3, this,
                         &Compositor::bind_xdg_output_manager);
    viewporter_global_ =
        wl_global_create(display_, &wp_viewporter_interface, 1, this, &Compositor::bind_viewporter);
    fractional_scale_manager_global_ =
        wl_global_create(display_, &wp_fractional_scale_manager_v1_interface, 1, this,
                         &Compositor::bind_fractional_scale_manager);
}

void Compositor::destroy_xdg_globals() {
    cancel_window_grab();
    hovered_surface_ = nullptr;
    if (fractional_scale_manager_global_) {
        wl_global_destroy(fractional_scale_manager_global_);
        fractional_scale_manager_global_ = nullptr;
    }
    if (viewporter_global_) {
        wl_global_destroy(viewporter_global_);
        viewporter_global_ = nullptr;
    }
    if (xdg_output_manager_global_) {
        wl_global_destroy(xdg_output_manager_global_);
        xdg_output_manager_global_ = nullptr;
    }
    if (decoration_manager_global_) {
        wl_global_destroy(decoration_manager_global_);
        decoration_manager_global_ = nullptr;
    }
    if (xdg_wm_base_global_) {
        wl_global_destroy(xdg_wm_base_global_);
        xdg_wm_base_global_ = nullptr;
    }
    decorations_.destroy();
}

void Compositor::send_xdg_output_info(XdgOutputNode *node, bool initial) {
    if (!node || !node->slot || !node->slot->active || !node->resource) {
        return;
    }
    OutputSlot *slot = node->slot;
    int ver = wl_resource_get_version(node->resource);
    zxdg_output_v1_send_logical_position(node->resource, slot->x, slot->y);
    zxdg_output_v1_send_logical_size(node->resource, slot->width, slot->height);
    if (initial && ver >= ZXDG_OUTPUT_V1_NAME_SINCE_VERSION) {
        zxdg_output_v1_send_name(node->resource, slot->name);
    }
    if (initial && ver >= ZXDG_OUTPUT_V1_DESCRIPTION_SINCE_VERSION) {
        zxdg_output_v1_send_description(node->resource, "WinLinux Display Output");
    }
    if (ver < 3) {
        zxdg_output_v1_send_done(node->resource);
    } else if (node->wl_output_resource &&
               wl_resource_get_version(node->wl_output_resource) >= WL_OUTPUT_DONE_SINCE_VERSION) {
        wl_output_send_done(node->wl_output_resource);
    }
}

void Compositor::broadcast_xdg_output_info(OutputSlot *slot) {
    if (!slot || !slot->active) {
        return;
    }
    XdgOutputNode *node = nullptr;
    wl_list_for_each(node, &slot->xdg_outputs, link) {
        send_xdg_output_info(node, false);
    }
}

bool Compositor::is_surface_visible(const SurfaceRecord *surf) const {
    if (!surf || !surf->mapped || surf->is_cursor || !surf->texture) {
        return false;
    }
    if (surf->xdg_surface && surf->xdg_surface->toplevel &&
        surf->xdg_surface->toplevel->minimized) {
        return false;
    }
    return true;
}

bool Compositor::has_ssd(const SurfaceRecord *surf) const {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return false;
    }
    const XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    return tl->decoration_mode == DecorationMode::ServerSide && !tl->fullscreen;
}

gfx::Rect Compositor::window_frame_rect(const SurfaceRecord *surf) const {
    if (!is_surface_visible(surf)) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (has_ssd(surf)) {
        return ssd_outer_rect(surf->x, surf->y, surf->width, surf->height);
    }
    return surface_rect(surf);
}

WindowHit Compositor::window_hit_at(int32_t x, int32_t y, SurfaceRecord **out_surf, int32_t *out_lx,
                                    int32_t *out_ly) const {
    SurfaceRecord *surf = nullptr;
    wl_list_for_each_reverse(surf, &surfaces_, link) {
        if (!is_surface_visible(surf) || surf->width <= 0 || surf->height <= 0) {
            continue;
        }
        if (has_ssd(surf)) {
            bool is_max = surf->xdg_surface->toplevel->maximized;
            WindowHit h = ssd_hit_test(x, y, surf->x, surf->y, surf->width, surf->height, is_max);
            if (h == WindowHit::None) {
                continue;
            }
            if (h == WindowHit::Content) {
                int32_t lx = x - surf->x;
                int32_t ly = y - surf->y;
                if (surf->has_input_region && !surf->input_region.contains(lx, ly)) {
                    continue;
                }
                if (out_surf) *out_surf = surf;
                if (out_lx) *out_lx = lx;
                if (out_ly) *out_ly = ly;
                return WindowHit::Content;
            }
            if (out_surf) *out_surf = surf;
            if (out_lx) *out_lx = x - surf->x;
            if (out_ly) *out_ly = y - surf->y;
            return h;
        }

        int32_t lx = x - surf->x;
        int32_t ly = y - surf->y;
        if (lx < 0 || ly < 0 || lx >= surf->width || ly >= surf->height) {
            continue;
        }
        if (surf->has_input_region && !surf->input_region.contains(lx, ly)) {
            continue;
        }
        if (out_surf) *out_surf = surf;
        if (out_lx) *out_lx = lx;
        if (out_ly) *out_ly = ly;
        return WindowHit::Content;
    }
    if (out_surf) *out_surf = nullptr;
    return WindowHit::None;
}

void Compositor::ensure_titlebar_texture(SurfaceRecord *surf, uint32_t scale_120) {
    if (!has_ssd(surf) || surf->width <= 0) {
        return;
    }
    if (scale_120 < SCALE_100) {
        scale_120 = SCALE_100;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (!tl->titlebar_dirty && tl->titlebar_tex && tl->titlebar_w == surf->width &&
        tl->titlebar_scale_120 == scale_120) {
        return;
    }
    OutputSlot *tex_out = first_active_output();
    if (!tex_out) {
        return;
    }
    SurfaceTexture tex =
        decorations_.render_titlebar(tex_out->backend, tl->titlebar_tex, surf->width, tl->title,
                                     tl->activated, tl->maximized, tl->hovered_btn, scale_120);
    if (tex) {
        tl->titlebar_tex = tex;
        tl->titlebar_w = surf->width;
        tl->titlebar_scale_120 = scale_120;
        tl->titlebar_phys_w = static_cast<int32_t>(
            (static_cast<int64_t>(surf->width) * scale_120 + 60) / 120);
        tl->titlebar_phys_h = static_cast<int32_t>(
            (static_cast<int64_t>(SSD_TITLEBAR_HEIGHT) * scale_120 + 60) / 120);
        tl->titlebar_dirty = false;
    }
}

void Compositor::clear_deco_hover() {
    if (!hovered_surface_) {
        return;
    }
    SurfaceRecord *prev = hovered_surface_;
    hovered_surface_ = nullptr;
    if (prev->xdg_surface && prev->xdg_surface->toplevel &&
        prev->xdg_surface->toplevel->hovered_btn != DecoButton::None) {
        prev->xdg_surface->toplevel->hovered_btn = DecoButton::None;
        prev->xdg_surface->toplevel->titlebar_dirty = true;
        if (is_surface_visible(prev) && has_ssd(prev)) {
            add_damage_rect(ssd_titlebar_rect(prev->x, prev->y, prev->width));
        }
    }
}

void Compositor::update_deco_hover(SurfaceRecord *surf, WindowHit hit) {
    DecoButton btn = (surf && has_ssd(surf)) ? hit_to_deco_button(hit) : DecoButton::None;
    SurfaceRecord *target = (btn != DecoButton::None) ? surf : nullptr;

    if (hovered_surface_ && hovered_surface_ != target) {
        clear_deco_hover();
    }
    if (!target) {
        return;
    }
    XdgToplevelRecord *tl = target->xdg_surface->toplevel;
    if (tl->hovered_btn != btn) {
        tl->hovered_btn = btn;
        tl->titlebar_dirty = true;
        hovered_surface_ = target;
        add_damage_rect(ssd_titlebar_rect(target->x, target->y, target->width));
    }
}

void Compositor::send_toplevel_configure(SurfaceRecord *surf, int32_t width, int32_t height) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    XdgSurfaceRecord *xdg = surf->xdg_surface;
    XdgToplevelRecord *tl = xdg->toplevel;

    if (tl->decoration && tl->decoration->resource) {
        uint32_t mode = (tl->pending_deco_mode == DecorationMode::ServerSide)
                            ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                            : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
        zxdg_toplevel_decoration_v1_send_configure(tl->decoration->resource, mode);
    }

    struct wl_array states;
    wl_array_init(&states);
    if (tl->pending_maximized) {
        append_state(&states, XDG_TOPLEVEL_STATE_MAXIMIZED);
    }
    if (tl->pending_fullscreen) {
        append_state(&states, XDG_TOPLEVEL_STATE_FULLSCREEN);
    }
    if (tl->pending_resizing) {
        append_state(&states, XDG_TOPLEVEL_STATE_RESIZING);
    }
    if (tl->activated) {
        append_state(&states, XDG_TOPLEVEL_STATE_ACTIVATED);
    }

    if (wl_resource_get_version(tl->resource) >= XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION &&
        !xdg->initial_configure_sent) {
        struct wl_array caps;
        wl_array_init(&caps);
        append_state(&caps, XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE);
        append_state(&caps, XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN);
        append_state(&caps, XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE);
        xdg_toplevel_send_wm_capabilities(tl->resource, &caps);
        wl_array_release(&caps);
    }

    xdg_toplevel_send_configure(tl->resource, width, height, &states);
    wl_array_release(&states);

    uint32_t serial = wl_display_next_serial(display_);
    xdg->last_configure_serial = serial;
    xdg->initial_configure_sent = true;
    xdg_surface_send_configure(xdg->resource, serial);
}

void Compositor::send_toplevel_close(SurfaceRecord *surf) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel ||
        !surf->xdg_surface->toplevel->resource) {
        return;
    }
    xdg_toplevel_send_close(surf->xdg_surface->toplevel->resource);
}

void Compositor::set_toplevel_activated(SurfaceRecord *surf, bool activated) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (tl->activated == activated) {
        return;
    }
    tl->activated = activated;
    if (has_ssd(surf) && is_surface_visible(surf)) {
        tl->titlebar_dirty = true;
        add_damage_rect(window_frame_rect(surf));
    }
    if (surf->xdg_surface->initial_configure_sent) {
        int32_t w = surf->width > 0 ? surf->width : 0;
        int32_t h = surf->height > 0 ? surf->height : 0;
        send_toplevel_configure(surf, w, h);
    }
}

void Compositor::set_toplevel_maximized(SurfaceRecord *surf, bool maximized) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (tl->pending_maximized == maximized && tl->maximized == maximized) {
        return;
    }

    OutputSlot *target = output_for_surface(surf);
    gfx::Rect out = output_slot_rect(target);
    gfx::Rect old_frame = window_frame_rect(surf);

    if (maximized) {
        if (!tl->maximized && !tl->fullscreen && surf->mapped) {
            tl->saved_x = surf->x;
            tl->saved_y = surf->y;
            tl->saved_w = surf->width;
            tl->saved_h = surf->height;
            tl->has_saved_geom = true;
        }
        tl->pending_maximized = true;
        tl->maximized = true;
        bool ssd = (tl->pending_deco_mode == DecorationMode::ServerSide && !tl->fullscreen);
        int32_t top_off = ssd ? SSD_TITLEBAR_HEIGHT : 0;
        int32_t target_w = out.w > 0 ? out.w : 640;
        int32_t target_h = out.h > top_off ? (out.h - top_off) : 480;
        surf->x = out.x;
        surf->y = out.y + top_off;
        surf->placed = true;
        tl->titlebar_dirty = true;
        add_damage_rect(old_frame);
        add_damage_rect(window_frame_rect(surf));
        update_surface_outputs(surf);
        send_toplevel_configure(surf, target_w, target_h);
    } else {
        tl->pending_maximized = false;
        tl->maximized = false;
        int32_t target_w = tl->has_saved_geom ? tl->saved_w : 0;
        int32_t target_h = tl->has_saved_geom ? tl->saved_h : 0;
        if (tl->has_saved_geom) {
            surf->x = tl->saved_x;
            surf->y = tl->saved_y;
            surf->placed = true;
        }
        tl->titlebar_dirty = true;
        add_damage_rect(old_frame);
        add_damage_rect(window_frame_rect(surf));
        update_surface_outputs(surf);
        send_toplevel_configure(surf, target_w, target_h);
    }
}

void Compositor::set_toplevel_fullscreen(SurfaceRecord *surf, bool fullscreen,
                                         OutputSlot *target_output) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (tl->pending_fullscreen == fullscreen && tl->fullscreen == fullscreen && !target_output) {
        return;
    }

    OutputSlot *target = (target_output && target_output->active) ? target_output
                                                                  : output_for_surface(surf);
    gfx::Rect out = output_slot_rect(target);
    gfx::Rect old_frame = window_frame_rect(surf);

    if (fullscreen) {
        if (!tl->maximized && !tl->fullscreen && surf->mapped) {
            tl->saved_x = surf->x;
            tl->saved_y = surf->y;
            tl->saved_w = surf->width;
            tl->saved_h = surf->height;
            tl->has_saved_geom = true;
        }
        tl->pending_fullscreen = true;
        tl->fullscreen = true;
        surf->x = out.x;
        surf->y = out.y;
        surf->placed = true;
        add_damage_rect(old_frame);
        add_damage_rect(window_frame_rect(surf));
        update_surface_outputs(surf);
        send_toplevel_configure(surf, out.w > 0 ? out.w : 640, out.h > 0 ? out.h : 480);
    } else {
        tl->pending_fullscreen = false;
        tl->fullscreen = false;
        int32_t target_w = tl->has_saved_geom ? tl->saved_w : 0;
        int32_t target_h = tl->has_saved_geom ? tl->saved_h : 0;
        if (tl->has_saved_geom) {
            surf->x = tl->saved_x;
            surf->y = tl->saved_y;
            surf->placed = true;
        }
        tl->titlebar_dirty = true;
        add_damage_rect(old_frame);
        add_damage_rect(window_frame_rect(surf));
        update_surface_outputs(surf);
        send_toplevel_configure(surf, target_w, target_h);
    }
}

void Compositor::set_toplevel_minimized(SurfaceRecord *surf, bool minimized) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (tl->minimized == minimized) {
        return;
    }

    if (minimized) {
        gfx::Rect old_frame = window_frame_rect(surf);
        if (grab_.surface == surf) {
            cancel_window_grab();
        }
        if (hovered_surface_ == surf) {
            clear_deco_hover();
        }
        tl->minimized = true;
        update_surface_outputs(surf);
        add_damage_rect(old_frame);
        if (pointer_focus_ == surf) {
            set_pointer_focus(nullptr, 0, 0);
            update_pointer_focus(ptr_x_, ptr_y_, 0, false);
        }
        if (keyboard_focus_ == surf) {
            set_keyboard_focus(topmost_mapped_surface(surf));
        }
    } else {
        tl->minimized = false;
        raise_surface(surf);
        set_keyboard_focus(surf);
        update_surface_outputs(surf);
        add_damage_rect(window_frame_rect(surf));
        update_pointer_focus(ptr_x_, ptr_y_, 0, false);
    }
}

void Compositor::begin_interactive_move(SurfaceRecord *surf, uint32_t button) {
    if (!is_surface_visible(surf)) {
        return;
    }
    if (surf->xdg_surface && surf->xdg_surface->toplevel &&
        surf->xdg_surface->toplevel->maximized) {
        XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
        int32_t restore_w = tl->has_saved_geom && tl->saved_w > 0 ? tl->saved_w : surf->width;
        OutputSlot *out = output_at_point(ptr_x_, ptr_y_);
        gfx::Rect out_r = out ? output_slot_rect(out) : desktop_bounds();
        set_toplevel_maximized(surf, false);
        int32_t new_x = ptr_x_ - restore_w / 2;
        if (new_x < out_r.x) new_x = out_r.x;
        int32_t new_y = out_r.y + (has_ssd(surf) ? SSD_TITLEBAR_HEIGHT : 0);
        move_surface(surf, new_x, new_y);
    }

    if (pointer_focus_) {
        set_pointer_focus(nullptr, 0, 0);
    }
    clear_deco_hover();

    grab_.mode = GrabMode::Move;
    grab_.surface = surf;
    grab_.button = button;
    grab_.deco_btn = DecoButton::None;
    grab_.resize_edges = 0;
    grab_.start_ptr_x = ptr_x_;
    grab_.start_ptr_y = ptr_y_;
    grab_.start_win_x = surf->x;
    grab_.start_win_y = surf->y;
    grab_.start_win_w = surf->width;
    grab_.start_win_h = surf->height;
    grab_.last_cfg_w = surf->width;
    grab_.last_cfg_h = surf->height;
}

void Compositor::begin_interactive_resize(SurfaceRecord *surf, uint32_t button, uint32_t edges) {
    if (!is_surface_visible(surf) || !surf->xdg_surface || !surf->xdg_surface->toplevel ||
        edges == 0) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (tl->maximized || tl->fullscreen) {
        return;
    }

    if (pointer_focus_) {
        set_pointer_focus(nullptr, 0, 0);
    }
    clear_deco_hover();

    grab_.mode = GrabMode::Resize;
    grab_.surface = surf;
    grab_.button = button;
    grab_.deco_btn = DecoButton::None;
    grab_.resize_edges = edges;
    grab_.start_ptr_x = ptr_x_;
    grab_.start_ptr_y = ptr_y_;
    grab_.start_win_x = surf->x;
    grab_.start_win_y = surf->y;
    grab_.start_win_w = surf->width;
    grab_.start_win_h = surf->height;
    grab_.last_cfg_w = surf->width;
    grab_.last_cfg_h = surf->height;

    tl->pending_resizing = true;
    tl->resizing = true;
    tl->resize_anchor_active = true;
    tl->resize_anchor_edges = edges;
    tl->resize_anchor_right = surf->x + surf->width;
    tl->resize_anchor_bottom = surf->y + surf->height;
    send_toplevel_configure(surf, surf->width, surf->height);
}

void Compositor::cancel_window_grab() {
    if (grab_.mode == GrabMode::Resize && grab_.surface && grab_.surface->xdg_surface &&
        grab_.surface->xdg_surface->toplevel) {
        XdgToplevelRecord *tl = grab_.surface->xdg_surface->toplevel;
        tl->pending_resizing = false;
        tl->resizing = false;
        tl->resize_anchor_active = false;
    }
    memset(&grab_, 0, sizeof(grab_));
    grab_.mode = GrabMode::None;
}

bool Compositor::handle_grab_motion(int32_t x, int32_t y) {
    if (grab_.mode == GrabMode::None) {
        return false;
    }
    if (!grab_.surface || !is_surface_visible(grab_.surface)) {
        cancel_window_grab();
        return false;
    }

    if (grab_.mode == GrabMode::Move) {
        int32_t nx = grab_.start_win_x + (x - grab_.start_ptr_x);
        int32_t ny = grab_.start_win_y + (y - grab_.start_ptr_y);
        gfx::Rect bb = desktop_bounds();
        int32_t min_y = bb.y + (has_ssd(grab_.surface) ? SSD_TITLEBAR_HEIGHT : 0);
        if (ny < min_y) ny = min_y;
        if (bb.h > 0 && ny > bb.bottom() - 24) ny = static_cast<int32_t>(bb.bottom()) - 24;
        if (nx + grab_.surface->width < bb.x + 32) nx = bb.x + 32 - grab_.surface->width;
        if (bb.w > 0 && nx > bb.right() - 32) nx = static_cast<int32_t>(bb.right()) - 32;
        move_surface(grab_.surface, nx, ny);
        return true;
    }

    if (grab_.mode == GrabMode::Resize) {
        XdgToplevelRecord *tl = grab_.surface->xdg_surface->toplevel;
        int32_t dx = x - grab_.start_ptr_x;
        int32_t dy = y - grab_.start_ptr_y;
        int32_t nw = grab_.start_win_w;
        int32_t nh = grab_.start_win_h;

        if ((grab_.resize_edges & XDG_TOPLEVEL_RESIZE_EDGE_LEFT) != 0) {
            nw = grab_.start_win_w - dx;
        } else if ((grab_.resize_edges & XDG_TOPLEVEL_RESIZE_EDGE_RIGHT) != 0) {
            nw = grab_.start_win_w + dx;
        }
        if ((grab_.resize_edges & XDG_TOPLEVEL_RESIZE_EDGE_TOP) != 0) {
            nh = grab_.start_win_h - dy;
        } else if ((grab_.resize_edges & XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM) != 0) {
            nh = grab_.start_win_h + dy;
        }

        int32_t min_w = tl->min_w > MIN_WINDOW_WIDTH ? tl->min_w : MIN_WINDOW_WIDTH;
        int32_t min_h = tl->min_h > MIN_WINDOW_HEIGHT ? tl->min_h : MIN_WINDOW_HEIGHT;
        if (nw < min_w) nw = min_w;
        if (nh < min_h) nh = min_h;
        if (tl->max_w > 0 && nw > tl->max_w) nw = tl->max_w;
        if (tl->max_h > 0 && nh > tl->max_h) nh = tl->max_h;

        if (nw != grab_.last_cfg_w || nh != grab_.last_cfg_h) {
            grab_.last_cfg_w = nw;
            grab_.last_cfg_h = nh;
            send_toplevel_configure(grab_.surface, nw, nh);
        }
        return true;
    }

    if (grab_.mode == GrabMode::DecoButtonPress) {
        SurfaceRecord *hit_surf = nullptr;
        WindowHit hit = window_hit_at(x, y, &hit_surf, nullptr, nullptr);
        if (hit_surf == grab_.surface && hit_to_deco_button(hit) == grab_.deco_btn) {
            update_deco_hover(hit_surf, hit);
        } else {
            clear_deco_hover();
        }
        return true;
    }

    return false;
}

bool Compositor::handle_wm_button_press(uint32_t button, uint32_t time_ms) {
    (void)time_ms;
    SurfaceRecord *hit_surf = nullptr;
    int32_t lx = 0;
    int32_t ly = 0;
    WindowHit hit = window_hit_at(ptr_x_, ptr_y_, &hit_surf, &lx, &ly);

    if (!hit_surf) {
        set_keyboard_focus(nullptr);
        return false;
    }

    raise_surface(hit_surf);
    set_keyboard_focus(hit_surf);

    /* Alt+Left drag moves any window (SSD or CSD); Alt+Right drag resizes bottom-right. */
    if ((active_gfx_modifiers() & GFX_MOD_ALT) != 0) {
        if (button == BTN_LEFT) {
            begin_interactive_move(hit_surf, button);
            return true;
        }
        if (button == BTN_RIGHT && hit_surf->xdg_surface && hit_surf->xdg_surface->toplevel) {
            begin_interactive_resize(hit_surf, button, XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT);
            return true;
        }
    }

    if (hit == WindowHit::Content) {
        return false;
    }

    if (button == BTN_LEFT) {
        if (hit == WindowHit::Titlebar) {
            begin_interactive_move(hit_surf, button);
            return true;
        }
        if (hit == WindowHit::BtnClose || hit == WindowHit::BtnMaximize ||
            hit == WindowHit::BtnMinimize) {
            grab_.mode = GrabMode::DecoButtonPress;
            grab_.surface = hit_surf;
            grab_.button = button;
            grab_.deco_btn = hit_to_deco_button(hit);
            update_deco_hover(hit_surf, hit);
            return true;
        }
        uint32_t edges = window_hit_to_resize_edges(hit);
        if (edges != 0) {
            begin_interactive_resize(hit_surf, button, edges);
            return true;
        }
    }
    return true;
}

bool Compositor::handle_wm_button_release(uint32_t button, uint32_t time_ms) {
    if (grab_.mode == GrabMode::None) {
        return false;
    }
    if (button != grab_.button) {
        return true;
    }

    GrabMode mode = grab_.mode;
    SurfaceRecord *surf = grab_.surface;
    DecoButton deco_btn = grab_.deco_btn;

    if (mode == GrabMode::Resize && surf && surf->xdg_surface && surf->xdg_surface->toplevel) {
        XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
        tl->pending_resizing = false;
        tl->resizing = false;
        send_toplevel_configure(surf, grab_.last_cfg_w, grab_.last_cfg_h);
    }

    memset(&grab_, 0, sizeof(grab_));
    grab_.mode = GrabMode::None;

    if (mode == GrabMode::DecoButtonPress && surf && is_surface_visible(surf)) {
        SurfaceRecord *hit_surf = nullptr;
        WindowHit hit = window_hit_at(ptr_x_, ptr_y_, &hit_surf, nullptr, nullptr);
        if (hit_surf == surf && hit_to_deco_button(hit) == deco_btn) {
            if (deco_btn == DecoButton::Close) {
                send_toplevel_close(surf);
            } else if (deco_btn == DecoButton::Maximize && surf->xdg_surface &&
                       surf->xdg_surface->toplevel) {
                set_toplevel_maximized(surf, !surf->xdg_surface->toplevel->maximized);
            } else if (deco_btn == DecoButton::Minimize) {
                set_toplevel_minimized(surf, true);
            }
        }
    }

    update_pointer_focus(ptr_x_, ptr_y_, time_ms, false);
    return true;
}

bool Compositor::handle_wm_shortcut(uint16_t keycode, uint32_t eff_mods) {
    if ((eff_mods & GFX_MOD_ALT) == 0 || (eff_mods & GFX_MOD_CTRL) != 0) {
        return false;
    }
    if (keycode == KEY_F4) {
        if (keyboard_focus_ && keyboard_focus_->xdg_surface &&
            keyboard_focus_->xdg_surface->toplevel) {
            send_toplevel_close(keyboard_focus_);
        }
        return true;
    }
    if (keycode == KEY_TAB) {
        /* Cycle bottom-most visible non-focused surface to top and activate it. */
        SurfaceRecord *candidate = nullptr;
        SurfaceRecord *surf = nullptr;
        wl_list_for_each(surf, &surfaces_, link) {
            if (is_surface_visible(surf) && surf != keyboard_focus_) {
                candidate = surf;
                break;
            }
        }
        if (candidate) {
            raise_surface(candidate);
            set_keyboard_focus(candidate);
        }
        return true;
    }
    return false;
}

void Compositor::on_xdg_surface_commit_pre_buffer(SurfaceRecord *surf) {
    if (!surf || !surf->xdg_surface) {
        return;
    }
    XdgSurfaceRecord *xdg = surf->xdg_surface;
    if (xdg->pending_has_geometry) {
        xdg->has_geometry = true;
        xdg->geometry = xdg->pending_geometry;
        xdg->pending_has_geometry = false;
    }

    XdgToplevelRecord *tl = xdg->toplevel;
    if (!tl) {
        return;
    }

    /* Initial empty commit triggers the initial configure handshake per xdg-shell spec. */
    if (!xdg->initial_configure_sent && !surf->pending_buffer_attached && !surf->mapped) {
        tl->activated = true;
        send_toplevel_configure(surf, 0, 0);
        return;
    }

    if (xdg->has_acked_configure) {
        bool deco_changed = (tl->decoration_mode != tl->pending_deco_mode);
        if (deco_changed) {
            gfx::Rect old_frame = window_frame_rect(surf);
            tl->decoration_mode = tl->pending_deco_mode;
            tl->titlebar_dirty = true;
            add_damage_rect(old_frame);
            if (is_surface_visible(surf)) {
                add_damage_rect(window_frame_rect(surf));
            }
        }
        tl->maximized = tl->pending_maximized;
        tl->fullscreen = tl->pending_fullscreen;
        tl->resizing = tl->pending_resizing;
    }
}

void Compositor::on_xdg_surface_commit_post_buffer(SurfaceRecord *surf, int32_t old_w,
                                                   int32_t old_h) {
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = surf->xdg_surface->toplevel;
    if (tl->resize_anchor_active && (surf->width != old_w || surf->height != old_h)) {
        gfx::Rect old_frame = window_frame_rect(surf);
        if ((tl->resize_anchor_edges & XDG_TOPLEVEL_RESIZE_EDGE_LEFT) != 0) {
            surf->x = tl->resize_anchor_right - surf->width;
        }
        if ((tl->resize_anchor_edges & XDG_TOPLEVEL_RESIZE_EDGE_TOP) != 0) {
            surf->y = tl->resize_anchor_bottom - surf->height;
        }
        add_damage_rect(old_frame);
        add_damage_rect(window_frame_rect(surf));
        if (grab_.mode != GrabMode::Resize || grab_.surface != surf) {
            tl->resize_anchor_active = false;
        }
    }
    if (has_ssd(surf) && surf->width != old_w) {
        tl->titlebar_dirty = true;
        add_damage_rect(window_frame_rect(surf));
    }
}

void Compositor::cleanup_surface_xdg(SurfaceRecord *surf) {
    if (!surf) {
        return;
    }
    if (grab_.surface == surf) {
        cancel_window_grab();
    }
    if (hovered_surface_ == surf) {
        hovered_surface_ = nullptr;
    }
    if (surf->xdg_surface) {
        if (surf->xdg_surface->toplevel && surf->xdg_surface->toplevel->titlebar_tex) {
            OutputSlot *tex_out = first_active_output();
            if (tex_out) {
                tex_out->backend.destroy_texture(surf->xdg_surface->toplevel->titlebar_tex);
            }
            surf->xdg_surface->toplevel->titlebar_tex = nullptr;
        }
        surf->xdg_surface->surface = nullptr;
        surf->xdg_surface = nullptr;
    }
}

bool Compositor::maximize_surface_by_id(uint32_t surface_id) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return false;
    }
    set_toplevel_maximized(surf, true);
    return true;
}

bool Compositor::unmaximize_surface_by_id(uint32_t surface_id) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return false;
    }
    set_toplevel_maximized(surf, false);
    return true;
}

bool Compositor::minimize_surface_by_id(uint32_t surface_id) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return false;
    }
    set_toplevel_minimized(surf, true);
    return true;
}

bool Compositor::restore_surface_by_id(uint32_t surface_id) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return false;
    }
    set_toplevel_minimized(surf, false);
    return true;
}

bool Compositor::close_surface_by_id(uint32_t surface_id) {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->xdg_surface || !surf->xdg_surface->toplevel) {
        return false;
    }
    send_toplevel_close(surf);
    return true;
}

bool Compositor::surface_is_minimized(uint32_t surface_id) const {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    return surf && surf->xdg_surface && surf->xdg_surface->toplevel &&
           surf->xdg_surface->toplevel->minimized;
}

bool Compositor::surface_is_maximized(uint32_t surface_id) const {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    return surf && surf->xdg_surface && surf->xdg_surface->toplevel &&
           surf->xdg_surface->toplevel->maximized;
}

bool Compositor::surface_has_ssd(uint32_t surface_id) const {
    return has_ssd(find_surface_by_id(surface_id));
}

gfx::Rect Compositor::surface_geometry_by_id(uint32_t surface_id) const {
    SurfaceRecord *surf = find_surface_by_id(surface_id);
    if (!surf || !surf->mapped) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{surf->x, surf->y, surf->width, surf->height};
}

/* ---- xdg_wm_base / xdg_surface / xdg_toplevel / xdg_decoration protocol callbacks ---- */

void Compositor::xdg_wm_base_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::xdg_wm_base_create_positioner(struct wl_client *client,
                                               struct wl_resource *resource, uint32_t id) {
    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &xdg_positioner_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *pos = static_cast<XdgPositionerRecord *>(calloc(1, sizeof(XdgPositionerRecord)));
    if (!pos) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    wl_resource_set_implementation(res, get_positioner_impl(), pos, on_positioner_destroy);
}

void Compositor::xdg_wm_base_get_xdg_surface(struct wl_client *client, struct wl_resource *resource,
                                             uint32_t id, struct wl_resource *surface_res) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(surface_res));
    if (!self || !surf) {
        return;
    }
    if (surf->xdg_surface || surf->is_cursor) {
        wl_resource_post_error(resource, XDG_WM_BASE_ERROR_ROLE,
                               "wl_surface already has a role");
        return;
    }

    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &xdg_surface_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *xdg = static_cast<XdgSurfaceRecord *>(calloc(1, sizeof(XdgSurfaceRecord)));
    if (!xdg) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    xdg->comp = self;
    xdg->surface = surf;
    xdg->resource = res;
    surf->xdg_surface = xdg;

    static struct xdg_surface_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::xdg_surface_destroy;
        impl.get_toplevel = &Compositor::xdg_surface_get_toplevel;
        impl.get_popup = &Compositor::xdg_surface_get_popup;
        impl.set_window_geometry = &Compositor::xdg_surface_set_window_geometry;
        impl.ack_configure = &Compositor::xdg_surface_ack_configure;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, xdg, &Compositor::on_xdg_surface_destroy);
}

void Compositor::xdg_wm_base_pong(struct wl_client *client, struct wl_resource *resource,
                                  uint32_t serial) {
    (void)client;
    (void)resource;
    (void)serial;
}

void Compositor::bind_xdg_wm_base(struct wl_client *client, void *data, uint32_t version,
                                  uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 6u ? version : 6u;
    struct wl_resource *res =
        wl_resource_create(client, &xdg_wm_base_interface, static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct xdg_wm_base_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::xdg_wm_base_destroy;
        impl.create_positioner = &Compositor::xdg_wm_base_create_positioner;
        impl.get_xdg_surface = &Compositor::xdg_wm_base_get_xdg_surface;
        impl.pong = &Compositor::xdg_wm_base_pong;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

void Compositor::xdg_surface_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_xdg_surface_destroy(struct wl_resource *resource) {
    auto *xdg = static_cast<XdgSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!xdg) {
        return;
    }
    if (xdg->toplevel) {
        xdg->toplevel->xdg_surface = nullptr;
    }
    if (xdg->surface) {
        if (xdg->surface->xdg_surface == xdg) {
            xdg->surface->xdg_surface = nullptr;
        }
    }
    free(xdg);
}

void Compositor::xdg_surface_get_toplevel(struct wl_client *client, struct wl_resource *resource,
                                          uint32_t id) {
    auto *xdg = static_cast<XdgSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!xdg || !xdg->comp) {
        return;
    }
    if (xdg->toplevel) {
        wl_resource_post_error(resource, XDG_SURFACE_ERROR_ALREADY_CONSTRUCTED,
                               "xdg_surface already has a toplevel role");
        return;
    }

    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &xdg_toplevel_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *tl = static_cast<XdgToplevelRecord *>(calloc(1, sizeof(XdgToplevelRecord)));
    if (!tl) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    tl->xdg_surface = xdg;
    tl->resource = res;
    tl->decoration_mode = DecorationMode::ClientSide;
    tl->pending_deco_mode = DecorationMode::ClientSide;
    tl->titlebar_dirty = true;
    xdg->toplevel = tl;

    static struct xdg_toplevel_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::xdg_toplevel_destroy;
        impl.set_parent = &Compositor::xdg_toplevel_set_parent;
        impl.set_title = &Compositor::xdg_toplevel_set_title;
        impl.set_app_id = &Compositor::xdg_toplevel_set_app_id;
        impl.show_window_menu = &Compositor::xdg_toplevel_show_window_menu;
        impl.move = &Compositor::xdg_toplevel_move;
        impl.resize = &Compositor::xdg_toplevel_resize;
        impl.set_max_size = &Compositor::xdg_toplevel_set_max_size;
        impl.set_min_size = &Compositor::xdg_toplevel_set_min_size;
        impl.set_maximized = &Compositor::xdg_toplevel_set_maximized;
        impl.unset_maximized = &Compositor::xdg_toplevel_unset_maximized;
        impl.set_fullscreen = &Compositor::xdg_toplevel_set_fullscreen;
        impl.unset_fullscreen = &Compositor::xdg_toplevel_unset_fullscreen;
        impl.set_minimized = &Compositor::xdg_toplevel_set_minimized;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, tl, &Compositor::on_xdg_toplevel_destroy);
}

void Compositor::xdg_surface_get_popup(struct wl_client *client, struct wl_resource *resource,
                                       uint32_t id, struct wl_resource *parent,
                                       struct wl_resource *positioner) {
    (void)parent;
    (void)positioner;
    /* Full xdg_popup positioning and grabs arrive in roadmap task 8.9. */
    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &xdg_popup_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
    }
}

void Compositor::xdg_surface_set_window_geometry(struct wl_client *client,
                                                 struct wl_resource *resource, int32_t x, int32_t y,
                                                 int32_t width, int32_t height) {
    (void)client;
    auto *xdg = static_cast<XdgSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!xdg) {
        return;
    }
    if (width <= 0 || height <= 0) {
        wl_resource_post_error(resource, XDG_SURFACE_ERROR_INVALID_SIZE,
                               "invalid window geometry %dx%d", width, height);
        return;
    }
    xdg->pending_has_geometry = true;
    xdg->pending_geometry = gfx::Rect{x, y, width, height};
}

void Compositor::xdg_surface_ack_configure(struct wl_client *client, struct wl_resource *resource,
                                           uint32_t serial) {
    (void)client;
    auto *xdg = static_cast<XdgSurfaceRecord *>(wl_resource_get_user_data(resource));
    if (!xdg) {
        return;
    }
    xdg->has_acked_configure = true;
    xdg->acked_serial = serial;
}

void Compositor::xdg_toplevel_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_xdg_toplevel_destroy(struct wl_resource *resource) {
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (!tl) {
        return;
    }
    if (tl->decoration) {
        tl->decoration->toplevel = nullptr;
        tl->decoration = nullptr;
    }
    if (tl->xdg_surface) {
        if (tl->titlebar_tex && tl->xdg_surface->comp) {
            OutputSlot *tex_out = tl->xdg_surface->comp->first_active_output();
            if (tex_out) {
                tex_out->backend.destroy_texture(tl->titlebar_tex);
            }
            tl->titlebar_tex = nullptr;
        }
        if (tl->xdg_surface->surface && tl->xdg_surface->comp) {
            SurfaceRecord *surf = tl->xdg_surface->surface;
            if (tl->xdg_surface->comp->grab_.surface == surf) {
                tl->xdg_surface->comp->cancel_window_grab();
            }
            if (tl->xdg_surface->comp->hovered_surface_ == surf) {
                tl->xdg_surface->comp->hovered_surface_ = nullptr;
            }
        }
        if (tl->xdg_surface->toplevel == tl) {
            tl->xdg_surface->toplevel = nullptr;
        }
    }
    free(tl);
}

void Compositor::xdg_toplevel_set_parent(struct wl_client *client, struct wl_resource *resource,
                                         struct wl_resource *parent) {
    (void)client;
    (void)resource;
    (void)parent;
}

void Compositor::xdg_toplevel_set_title(struct wl_client *client, struct wl_resource *resource,
                                        const char *title) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (!tl) {
        return;
    }
    snprintf(tl->title, sizeof(tl->title), "%s", title ? title : "");
    tl->titlebar_dirty = true;
    if (tl->xdg_surface && tl->xdg_surface->comp && tl->xdg_surface->surface &&
        tl->xdg_surface->comp->is_surface_visible(tl->xdg_surface->surface) &&
        tl->xdg_surface->comp->has_ssd(tl->xdg_surface->surface)) {
        SurfaceRecord *s = tl->xdg_surface->surface;
        tl->xdg_surface->comp->add_damage_rect(ssd_titlebar_rect(s->x, s->y, s->width));
    }
}

void Compositor::xdg_toplevel_set_app_id(struct wl_client *client, struct wl_resource *resource,
                                         const char *app_id) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (!tl) {
        return;
    }
    snprintf(tl->app_id, sizeof(tl->app_id), "%s", app_id ? app_id : "");
}

void Compositor::xdg_toplevel_show_window_menu(struct wl_client *client,
                                               struct wl_resource *resource,
                                               struct wl_resource *seat, uint32_t serial, int32_t x,
                                               int32_t y) {
    (void)client;
    (void)resource;
    (void)seat;
    (void)serial;
    (void)x;
    (void)y;
}

void Compositor::xdg_toplevel_move(struct wl_client *client, struct wl_resource *resource,
                                   struct wl_resource *seat, uint32_t serial) {
    (void)client;
    (void)seat;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (!tl || !tl->xdg_surface || !tl->xdg_surface->comp || !tl->xdg_surface->surface) {
        return;
    }
    Compositor *self = tl->xdg_surface->comp;
    if (self->pressed_button_count_ == 0 || serial != self->last_button_serial_) {
        return;
    }
    self->begin_interactive_move(tl->xdg_surface->surface, self->pressed_buttons_[0]);
}

void Compositor::xdg_toplevel_resize(struct wl_client *client, struct wl_resource *resource,
                                     struct wl_resource *seat, uint32_t serial, uint32_t edges) {
    (void)client;
    (void)seat;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (!tl || !tl->xdg_surface || !tl->xdg_surface->comp || !tl->xdg_surface->surface) {
        return;
    }
    Compositor *self = tl->xdg_surface->comp;
    if (self->pressed_button_count_ == 0 || serial != self->last_button_serial_) {
        return;
    }
    self->begin_interactive_resize(tl->xdg_surface->surface, self->pressed_buttons_[0], edges);
}

void Compositor::xdg_toplevel_set_max_size(struct wl_client *client, struct wl_resource *resource,
                                           int32_t width, int32_t height) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (!tl) {
        return;
    }
    if (width < 0 || height < 0) {
        wl_resource_post_error(resource, XDG_TOPLEVEL_ERROR_INVALID_SIZE, "invalid max size");
        return;
    }
    tl->max_w = width;
    tl->max_h = height;
}

void Compositor::xdg_toplevel_set_min_size(struct wl_client *client, struct wl_resource *resource,
                                           int32_t width, int32_t height) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (!tl) {
        return;
    }
    if (width < 0 || height < 0) {
        wl_resource_post_error(resource, XDG_TOPLEVEL_ERROR_INVALID_SIZE, "invalid min size");
        return;
    }
    tl->min_w = width;
    tl->min_h = height;
}

void Compositor::xdg_toplevel_set_maximized(struct wl_client *client,
                                            struct wl_resource *resource) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (tl && tl->xdg_surface && tl->xdg_surface->comp && tl->xdg_surface->surface) {
        tl->xdg_surface->comp->set_toplevel_maximized(tl->xdg_surface->surface, true);
    }
}

void Compositor::xdg_toplevel_unset_maximized(struct wl_client *client,
                                              struct wl_resource *resource) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (tl && tl->xdg_surface && tl->xdg_surface->comp && tl->xdg_surface->surface) {
        tl->xdg_surface->comp->set_toplevel_maximized(tl->xdg_surface->surface, false);
    }
}

void Compositor::xdg_toplevel_set_fullscreen(struct wl_client *client, struct wl_resource *resource,
                                             struct wl_resource *output) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (tl && tl->xdg_surface && tl->xdg_surface->comp && tl->xdg_surface->surface) {
        Compositor *self = tl->xdg_surface->comp;
        OutputSlot *target = self->output_from_wl_resource(output);
        self->set_toplevel_fullscreen(tl->xdg_surface->surface, true, target);
    }
}

void Compositor::xdg_toplevel_unset_fullscreen(struct wl_client *client,
                                               struct wl_resource *resource) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (tl && tl->xdg_surface && tl->xdg_surface->comp && tl->xdg_surface->surface) {
        tl->xdg_surface->comp->set_toplevel_fullscreen(tl->xdg_surface->surface, false);
    }
}

void Compositor::xdg_toplevel_set_minimized(struct wl_client *client,
                                            struct wl_resource *resource) {
    (void)client;
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(resource));
    if (tl && tl->xdg_surface && tl->xdg_surface->comp && tl->xdg_surface->surface) {
        tl->xdg_surface->comp->set_toplevel_minimized(tl->xdg_surface->surface, true);
    }
}

void Compositor::deco_mgr_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::deco_mgr_get_toplevel_decoration(struct wl_client *client,
                                                  struct wl_resource *resource, uint32_t id,
                                                  struct wl_resource *toplevel_res) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    auto *tl = static_cast<XdgToplevelRecord *>(wl_resource_get_user_data(toplevel_res));
    if (!self || !tl) {
        return;
    }
    if (tl->decoration) {
        wl_resource_post_error(resource, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_ALREADY_CONSTRUCTED,
                               "xdg_toplevel already has a decoration object");
        return;
    }
    if (tl->xdg_surface && tl->xdg_surface->surface && tl->xdg_surface->surface->mapped) {
        wl_resource_post_error(resource, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_UNCONFIGURED_BUFFER,
                               "xdg_toplevel already has a buffer attached");
        return;
    }

    int ver = wl_resource_get_version(resource);
    struct wl_resource *res =
        wl_resource_create(client, &zxdg_toplevel_decoration_v1_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *dec = static_cast<XdgDecorationRecord *>(calloc(1, sizeof(XdgDecorationRecord)));
    if (!dec) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    dec->comp = self;
    dec->toplevel = tl;
    dec->resource = res;
    tl->decoration = dec;
    /* ADR 0014: default to Server-Side Decorations unless client explicitly requests CSD. */
    tl->pending_deco_mode = DecorationMode::ServerSide;
    tl->titlebar_dirty = true;

    static struct zxdg_toplevel_decoration_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::toplevel_deco_destroy;
        impl.set_mode = &Compositor::toplevel_deco_set_mode;
        impl.unset_mode = &Compositor::toplevel_deco_unset_mode;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, dec, &Compositor::on_toplevel_deco_destroy);
}

void Compositor::bind_decoration_manager(struct wl_client *client, void *data, uint32_t version,
                                         uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 1u ? version : 1u;
    struct wl_resource *res = wl_resource_create(client, &zxdg_decoration_manager_v1_interface,
                                                 static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct zxdg_decoration_manager_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::deco_mgr_destroy;
        impl.get_toplevel_decoration = &Compositor::deco_mgr_get_toplevel_decoration;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

void Compositor::toplevel_deco_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::toplevel_deco_set_mode(struct wl_client *client, struct wl_resource *resource,
                                        uint32_t mode) {
    (void)client;
    auto *dec = static_cast<XdgDecorationRecord *>(wl_resource_get_user_data(resource));
    if (!dec || !dec->toplevel) {
        return;
    }
    if (mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE &&
        mode != ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE) {
        wl_resource_post_error(resource, ZXDG_TOPLEVEL_DECORATION_V1_ERROR_INVALID_MODE,
                               "invalid decoration mode %u", mode);
        return;
    }
    XdgToplevelRecord *tl = dec->toplevel;
    tl->has_requested_deco_mode = true;
    tl->requested_deco_mode = (mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE)
                                  ? DecorationMode::ServerSide
                                  : DecorationMode::ClientSide;
    /* ADR 0014: honor client CSD preference as well as SSD preference. */
    tl->pending_deco_mode = tl->requested_deco_mode;
    tl->titlebar_dirty = true;
    if (tl->xdg_surface && tl->xdg_surface->initial_configure_sent && tl->xdg_surface->surface) {
        int32_t w = tl->xdg_surface->surface->width > 0 ? tl->xdg_surface->surface->width : 0;
        int32_t h = tl->xdg_surface->surface->height > 0 ? tl->xdg_surface->surface->height : 0;
        dec->comp->send_toplevel_configure(tl->xdg_surface->surface, w, h);
    }
}

void Compositor::toplevel_deco_unset_mode(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    auto *dec = static_cast<XdgDecorationRecord *>(wl_resource_get_user_data(resource));
    if (!dec || !dec->toplevel) {
        return;
    }
    XdgToplevelRecord *tl = dec->toplevel;
    tl->has_requested_deco_mode = false;
    tl->pending_deco_mode = DecorationMode::ServerSide;
    tl->titlebar_dirty = true;
    if (tl->xdg_surface && tl->xdg_surface->initial_configure_sent && tl->xdg_surface->surface) {
        int32_t w = tl->xdg_surface->surface->width > 0 ? tl->xdg_surface->surface->width : 0;
        int32_t h = tl->xdg_surface->surface->height > 0 ? tl->xdg_surface->surface->height : 0;
        dec->comp->send_toplevel_configure(tl->xdg_surface->surface, w, h);
    }
}

void Compositor::on_toplevel_deco_destroy(struct wl_resource *resource) {
    auto *dec = static_cast<XdgDecorationRecord *>(wl_resource_get_user_data(resource));
    if (!dec) {
        return;
    }
    if (dec->toplevel) {
        dec->toplevel->decoration = nullptr;
        dec->toplevel->pending_deco_mode = DecorationMode::ClientSide;
    }
    free(dec);
}

void Compositor::xdg_output_mgr_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::xdg_output_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_xdg_output_destroy(struct wl_resource *resource) {
    auto *node = static_cast<XdgOutputNode *>(wl_resource_get_user_data(resource));
    if (node) {
        wl_list_remove(&node->link);
        free(node);
    }
}

void Compositor::xdg_output_mgr_get_xdg_output(struct wl_client *client,
                                               struct wl_resource *resource, uint32_t id,
                                               struct wl_resource *output) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    if (!self) {
        return;
    }
    int ver = wl_resource_get_version(resource);
    struct wl_resource *res = wl_resource_create(client, &zxdg_output_v1_interface, ver, id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *node = static_cast<XdgOutputNode *>(calloc(1, sizeof(XdgOutputNode)));
    if (!node) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    OutputSlot *slot = self->output_from_wl_resource(output);
    node->comp = self;
    node->slot = slot;
    node->resource = res;
    node->wl_output_resource = slot ? output : nullptr;
    wl_list_init(&node->link);
    if (slot) {
        wl_list_insert(slot->xdg_outputs.prev, &node->link);
    }

    static struct zxdg_output_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::xdg_output_destroy;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, node, &Compositor::on_xdg_output_destroy);
    if (slot) {
        self->send_xdg_output_info(node, true);
    }
}

void Compositor::bind_xdg_output_manager(struct wl_client *client, void *data, uint32_t version,
                                         uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 3u ? version : 3u;
    struct wl_resource *res = wl_resource_create(client, &zxdg_output_manager_v1_interface,
                                                 static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct zxdg_output_manager_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::xdg_output_mgr_destroy;
        impl.get_xdg_output = &Compositor::xdg_output_mgr_get_xdg_output;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

/* ---- wp_viewporter & wp_fractional_scale_manager_v1 (HiDPI 8.8) ---- */

void Compositor::viewporter_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::viewport_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_viewport_destroy(struct wl_resource *resource) {
    auto *vp = static_cast<ViewportRecord *>(wl_resource_get_user_data(resource));
    if (!vp) {
        return;
    }
    if (vp->surface) {
        if (vp->surface->viewport == vp) {
            vp->surface->viewport = nullptr;
        }
        vp->surface->pending_vp_has_src = false;
        vp->surface->pending_vp_has_dst = false;
    }
    free(vp);
}

void Compositor::viewport_set_source(struct wl_client *client, struct wl_resource *resource,
                                     wl_fixed_t x, wl_fixed_t y, wl_fixed_t width,
                                     wl_fixed_t height) {
    (void)client;
    auto *vp = static_cast<ViewportRecord *>(wl_resource_get_user_data(resource));
    if (!vp) {
        return;
    }
    if (!vp->surface) {
        wl_resource_post_error(resource, WP_VIEWPORT_ERROR_NO_SURFACE,
                               "associated wl_surface was destroyed");
        return;
    }
    wl_fixed_t neg1 = wl_fixed_from_int(-1);
    if (x == neg1 && y == neg1 && width == neg1 && height == neg1) {
        vp->surface->pending_vp_has_src = false;
        return;
    }
    if (x < 0 || y < 0 || width <= 0 || height <= 0) {
        wl_resource_post_error(resource, WP_VIEWPORT_ERROR_BAD_VALUE,
                               "invalid viewport source rect");
        return;
    }
    vp->surface->pending_vp_has_src = true;
    vp->surface->pending_vp_src_x = x;
    vp->surface->pending_vp_src_y = y;
    vp->surface->pending_vp_src_w = width;
    vp->surface->pending_vp_src_h = height;
}

void Compositor::viewport_set_destination(struct wl_client *client, struct wl_resource *resource,
                                          int32_t width, int32_t height) {
    (void)client;
    auto *vp = static_cast<ViewportRecord *>(wl_resource_get_user_data(resource));
    if (!vp) {
        return;
    }
    if (!vp->surface) {
        wl_resource_post_error(resource, WP_VIEWPORT_ERROR_NO_SURFACE,
                               "associated wl_surface was destroyed");
        return;
    }
    if (width == -1 && height == -1) {
        vp->surface->pending_vp_has_dst = false;
        return;
    }
    if (width <= 0 || height <= 0 || width > MAX_SURFACE_DIM || height > MAX_SURFACE_DIM) {
        wl_resource_post_error(resource, WP_VIEWPORT_ERROR_BAD_VALUE,
                               "invalid viewport destination size %dx%d", width, height);
        return;
    }
    vp->surface->pending_vp_has_dst = true;
    vp->surface->pending_vp_dst_w = width;
    vp->surface->pending_vp_dst_h = height;
}

void Compositor::viewporter_get_viewport(struct wl_client *client, struct wl_resource *resource,
                                         uint32_t id, struct wl_resource *surface_res) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(surface_res));
    if (!self || !surf) {
        return;
    }
    if (surf->viewport) {
        wl_resource_post_error(resource, WP_VIEWPORTER_ERROR_VIEWPORT_EXISTS,
                               "wl_surface already has a wp_viewport");
        return;
    }
    struct wl_resource *res =
        wl_resource_create(client, &wp_viewport_interface, wl_resource_get_version(resource), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *vp = static_cast<ViewportRecord *>(calloc(1, sizeof(ViewportRecord)));
    if (!vp) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    vp->comp = self;
    vp->surface = surf;
    vp->resource = res;
    surf->viewport = vp;

    static struct wp_viewport_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::viewport_destroy;
        impl.set_source = &Compositor::viewport_set_source;
        impl.set_destination = &Compositor::viewport_set_destination;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, vp, &Compositor::on_viewport_destroy);
}

void Compositor::bind_viewporter(struct wl_client *client, void *data, uint32_t version,
                                 uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 1u ? version : 1u;
    struct wl_resource *res =
        wl_resource_create(client, &wp_viewporter_interface, static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct wp_viewporter_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::viewporter_destroy;
        impl.get_viewport = &Compositor::viewporter_get_viewport;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

void Compositor::frac_scale_mgr_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::frac_scale_destroy(struct wl_client *client, struct wl_resource *resource) {
    (void)client;
    wl_resource_destroy(resource);
}

void Compositor::on_frac_scale_destroy(struct wl_resource *resource) {
    auto *fs = static_cast<FractionalScaleRecord *>(wl_resource_get_user_data(resource));
    if (!fs) {
        return;
    }
    if (fs->surface && fs->surface->fractional_scale == fs) {
        fs->surface->fractional_scale = nullptr;
        fs->surface->last_preferred_scale_120 = 0;
    }
    free(fs);
}

void Compositor::frac_scale_mgr_get_fractional_scale(struct wl_client *client,
                                                     struct wl_resource *resource, uint32_t id,
                                                     struct wl_resource *surface_res) {
    auto *self = static_cast<Compositor *>(wl_resource_get_user_data(resource));
    auto *surf = static_cast<SurfaceRecord *>(wl_resource_get_user_data(surface_res));
    if (!self || !surf) {
        return;
    }
    if (surf->fractional_scale) {
        wl_resource_post_error(resource,
                               WP_FRACTIONAL_SCALE_MANAGER_V1_ERROR_FRACTIONAL_SCALE_EXISTS,
                               "wl_surface already has a wp_fractional_scale_v1");
        return;
    }
    struct wl_resource *res = wl_resource_create(client, &wp_fractional_scale_v1_interface,
                                                 wl_resource_get_version(resource), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    auto *fs = static_cast<FractionalScaleRecord *>(calloc(1, sizeof(FractionalScaleRecord)));
    if (!fs) {
        wl_resource_destroy(res);
        wl_client_post_no_memory(client);
        return;
    }
    fs->comp = self;
    fs->surface = surf;
    fs->resource = res;
    surf->fractional_scale = fs;
    surf->last_preferred_scale_120 = 0;

    static struct wp_fractional_scale_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::frac_scale_destroy;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, fs, &Compositor::on_frac_scale_destroy);
    self->notify_surface_preferred_scale(surf);
}

void Compositor::bind_fractional_scale_manager(struct wl_client *client, void *data,
                                               uint32_t version, uint32_t id) {
    auto *self = static_cast<Compositor *>(data);
    uint32_t bound_ver = version < 1u ? version : 1u;
    struct wl_resource *res = wl_resource_create(client, &wp_fractional_scale_manager_v1_interface,
                                                 static_cast<int>(bound_ver), id);
    if (!res) {
        wl_client_post_no_memory(client);
        return;
    }
    static struct wp_fractional_scale_manager_v1_interface impl;
    static bool ready = false;
    if (!ready) {
        memset(&impl, 0, sizeof(impl));
        impl.destroy = &Compositor::frac_scale_mgr_destroy;
        impl.get_fractional_scale = &Compositor::frac_scale_mgr_get_fractional_scale;
        ready = true;
    }
    wl_resource_set_implementation(res, &impl, self, nullptr);
}

} // namespace comp
