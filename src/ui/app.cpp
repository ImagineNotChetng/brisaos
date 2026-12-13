#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "app.hpp"
#include "font_manager.hpp"

#include <errno.h>
#include <fcntl.h>
#include <fractional-scale-v1-client-protocol.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <viewporter-client-protocol.h>
#include <wayland-client.h>
#include <wlr-layer-shell-unstable-v1-client-protocol.h>
#include <xdg-decoration-unstable-v1-client-protocol.h>
#include <xdg-shell-client-protocol.h>
#include <xkbcommon/xkbcommon.h>

namespace ui {

namespace {

constexpr uint32_t DOUBLE_CLICK_MS = 400u;
constexpr int32_t DOUBLE_CLICK_DIST = 4;

constexpr int32_t CSD_TITLEBAR_HEIGHT = 32;
constexpr int32_t CSD_BUTTON_WIDTH = 42;
constexpr int32_t CSD_RESIZE_EDGE = 4;
constexpr int32_t CSD_RESIZE_CORNER = 10;

constexpr uint8_t CSD_BTN_NONE = 0;
constexpr uint8_t CSD_BTN_MINIMIZE = 1;
constexpr uint8_t CSD_BTN_MAXIMIZE = 2;
constexpr uint8_t CSD_BTN_CLOSE = 3;

constexpr gfx::Color CSD_BG_ACTIVE = gfx::Color::rgb(32, 38, 52);
constexpr gfx::Color CSD_BG_INACTIVE = gfx::Color::rgb(26, 30, 40);
constexpr gfx::Color CSD_SEP_ACTIVE = gfx::Color::rgb(52, 62, 82);
constexpr gfx::Color CSD_SEP_INACTIVE = gfx::Color::rgb(40, 45, 58);
constexpr gfx::Color CSD_BORDER_ACTIVE = gfx::Color::rgb(96, 165, 250);
constexpr gfx::Color CSD_BORDER_INACTIVE = gfx::Color::rgb(60, 68, 86);
constexpr gfx::Color CSD_TEXT_ACTIVE = gfx::Color::rgb(241, 245, 249);
constexpr gfx::Color CSD_TEXT_INACTIVE = gfx::Color::rgb(148, 163, 184);
constexpr gfx::Color CSD_BTN_HOVER = gfx::Color::rgb(54, 63, 84);
constexpr gfx::Color CSD_CLOSE_HOVER = gfx::Color::rgb(196, 43, 28);
constexpr gfx::Color CSD_ICON_ACTIVE = gfx::Color::rgb(226, 232, 240);
constexpr gfx::Color CSD_ICON_INACTIVE = gfx::Color::rgb(148, 163, 184);
constexpr gfx::Color CSD_ICON_WHITE = gfx::Color::rgb(255, 255, 255);

int create_shm_file(size_t size) {
    int fd = memfd_create("brisa-ui-shm", MFD_CLOEXEC);
    if (fd < 0) {
        char tmpl[] = "/tmp/brisa-ui-shm-XXXXXX";
        fd = mkostemp(tmpl, O_CLOEXEC);
        if (fd >= 0) {
            unlink(tmpl);
        }
    }
    if (fd < 0) {
        return -1;
    }
    if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

uint32_t premultiply_pixel(uint32_t px) {
    uint32_t a = (px >> 24) & 0xffu;
    if (a == 255u) {
        return px;
    }
    if (a == 0u) {
        return 0u;
    }
    uint32_t r = (((px >> 16) & 0xffu) * a + 127u) / 255u;
    uint32_t g = (((px >> 8) & 0xffu) * a + 127u) / 255u;
    uint32_t b = ((px & 0xffu) * a + 127u) / 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

void premultiply_rect(uint32_t *pixels, int32_t stride_px, gfx::Rect r) {
    if (r.empty()) {
        return;
    }
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        uint32_t *row = pixels + static_cast<size_t>(y) * static_cast<size_t>(stride_px);
        for (int32_t x = r.x; x < r.x + r.w; x++) {
            row[x] = premultiply_pixel(row[x]);
        }
    }
}

void clear_rect_zero(uint32_t *pixels, int32_t stride_px, gfx::Rect r) {
    if (r.empty()) {
        return;
    }
    for (int32_t y = r.y; y < r.y + r.h; y++) {
        uint32_t *row = pixels + static_cast<size_t>(y) * static_cast<size_t>(stride_px);
        memset(row + r.x, 0, static_cast<size_t>(r.w) * sizeof(uint32_t));
    }
}

gfx::Rect logical_damage_to_phys_rect(gfx::Rect r, uint32_t scale_120, int32_t phys_w,
                                      int32_t phys_h) {
    if (r.empty() || phys_w <= 0 || phys_h <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (scale_120 <= 120u) {
        return r.intersect(gfx::Rect{0, 0, phys_w, phys_h});
    }
    int64_t x0 = (static_cast<int64_t>(r.x) * scale_120) / 120 - 1;
    int64_t y0 = (static_cast<int64_t>(r.y) * scale_120) / 120 - 1;
    int64_t x1 = (static_cast<int64_t>(r.x + r.w) * scale_120 + 119) / 120 + 1;
    int64_t y1 = (static_cast<int64_t>(r.y + r.h) * scale_120 + 119) / 120 + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > phys_w) x1 = phys_w;
    if (y1 > phys_h) y1 = phys_h;
    if (x1 <= x0 || y1 <= y0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{static_cast<int32_t>(x0), static_cast<int32_t>(y0),
                     static_cast<int32_t>(x1 - x0), static_cast<int32_t>(y1 - y0)};
}

MouseButton linux_button_to_mouse(uint32_t button) {
    switch (button) {
    case BTN_LEFT:
        return MouseButton::Left;
    case BTN_RIGHT:
        return MouseButton::Right;
    case BTN_MIDDLE:
        return MouseButton::Middle;
    default:
        return MouseButton::None;
    }
}

void on_shm_buffer_release(void *data, struct wl_buffer *buffer) {
    static_cast<ShmSurface *>(data)->on_buffer_released(buffer);
}

const struct wl_buffer_listener SHM_BUFFER_LISTENER = {
    on_shm_buffer_release,
};

void on_output_geometry(void *, struct wl_output *, int32_t, int32_t, int32_t, int32_t, int32_t,
                        const char *, const char *, int32_t) {}
void on_output_mode(void *, struct wl_output *, uint32_t, int32_t, int32_t, int32_t) {}
void on_output_done(void *, struct wl_output *) {}
void on_output_scale(void *data, struct wl_output *, int32_t factor) {
    if (data && factor > 0) {
        *static_cast<int32_t *>(data) = factor;
    }
}
void on_output_name(void *, struct wl_output *, const char *) {}
void on_output_description(void *, struct wl_output *, const char *) {}

const struct wl_output_listener *output_listener() {
    static struct wl_output_listener l;
    l.geometry = on_output_geometry;
    l.mode = on_output_mode;
    l.done = on_output_done;
    l.scale = on_output_scale;
    l.name = on_output_name;
    l.description = on_output_description;
    return &l;
}

void on_toplevel_configure_bounds(void *, struct xdg_toplevel *, int32_t, int32_t) {}
void on_toplevel_wm_capabilities(void *, struct xdg_toplevel *, struct wl_array *) {}
void on_popup_repositioned(void *, struct xdg_popup *, uint32_t) {}

struct CursorVec2 {
    float x;
    float y;
};

float cursor_clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

float cursor_polygon_sdf(CursorVec2 p, const CursorVec2 *verts, int count) {
    float min_d2 = 1e9f;
    bool inside = false;
    for (int i = 0, j = count - 1; i < count; j = i++) {
        CursorVec2 a = verts[j];
        CursorVec2 b = verts[i];
        CursorVec2 e{b.x - a.x, b.y - a.y};
        CursorVec2 w{p.x - a.x, p.y - a.y};
        float e2 = e.x * e.x + e.y * e.y;
        float t = e2 > 0.0f ? cursor_clamp01((w.x * e.x + w.y * e.y) / e2) : 0.0f;
        float dx = w.x - e.x * t;
        float dy = w.y - e.y * t;
        float d2 = dx * dx + dy * dy;
        if (d2 < min_d2) {
            min_d2 = d2;
        }
        bool cond = ((a.y > p.y) != (b.y > p.y)) &&
                    (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x);
        if (cond) {
            inside = !inside;
        }
    }
    float dist = sqrtf(min_d2);
    return inside ? -dist : dist;
}

uint8_t cursor_sdf_cov(float d) {
    float cov = cursor_clamp01(0.5f - d);
    return static_cast<uint8_t>(cov * 255.0f + 0.5f);
}

void render_default_arrow_cursor(uint32_t *pixels, int32_t w, int32_t h) {
    static constexpr CursorVec2 ARROW_VERTS[7] = {
        {1.5f, 1.5f},
        {1.5f, 18.2f},
        {5.6f, 14.4f},
        {8.6f, 20.6f},
        {11.0f, 19.4f},
        {8.0f, 13.4f},
        {13.8f, 13.2f},
    };
    const gfx::Color shadow_col = gfx::Color::rgba(0, 0, 0, 72);
    const gfx::Color border_col = gfx::Color::rgb(20, 24, 32);
    const gfx::Color fill_col = gfx::Color::rgb(255, 255, 255);

    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            CursorVec2 p{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
            uint32_t px = 0;

            float d_shadow =
                cursor_polygon_sdf(CursorVec2{p.x - 1.4f, p.y - 1.8f}, ARROW_VERTS, 7) - 1.1f;
            float shadow_cov = cursor_clamp01((1.6f - d_shadow) / 2.8f);
            if (shadow_cov > 0.0f) {
                uint8_t sa = static_cast<uint8_t>(shadow_cov * static_cast<float>(shadow_col.a) +
                                                  0.5f);
                if (sa > 0) {
                    px = gfx::Color::rgba(shadow_col.r, shadow_col.g, shadow_col.b, sa).to_argb();
                }
            }

            float d = cursor_polygon_sdf(p, ARROW_VERTS, 7);
            uint8_t outer_cov = cursor_sdf_cov(d - 1.05f);
            if (outer_cov > 0) {
                px = gfx::blend_argb(
                    px, gfx::Color::rgba(border_col.r, border_col.g, border_col.b, outer_cov));
            }
            uint8_t inner_cov = cursor_sdf_cov(d + 0.05f);
            if (inner_cov > 0) {
                px = gfx::blend_argb(
                    px, gfx::Color::rgba(fill_col.r, fill_col.g, fill_col.b, inner_cov));
            }
            pixels[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
                premultiply_pixel(px);
        }
    }
}

} // namespace

/* ---------------- ShmSurface ---------------- */

ShmSurface::ShmSurface() : last_logical_w_(0), last_logical_h_(0), last_scale_120_(120u) {
    for (int i = 0; i < 2; i++) {
        slots_[i].pool = nullptr;
        slots_[i].buffer = nullptr;
        slots_[i].fd = -1;
        slots_[i].pixels = nullptr;
        slots_[i].byte_size = 0;
        slots_[i].phys_w = 0;
        slots_[i].phys_h = 0;
        slots_[i].transparent = false;
        slots_[i].busy = false;
        slots_[i].stale_damage.clear();
    }
}

ShmSurface::~ShmSurface() {
    reset();
}

void ShmSurface::destroy_slot(Slot &s) {
    if (s.buffer) {
        wl_buffer_destroy(s.buffer);
        s.buffer = nullptr;
    }
    if (s.pool) {
        wl_shm_pool_destroy(s.pool);
        s.pool = nullptr;
    }
    if (s.pixels) {
        munmap(s.pixels, s.byte_size);
        s.pixels = nullptr;
    }
    if (s.fd >= 0) {
        close(s.fd);
        s.fd = -1;
    }
    s.byte_size = 0;
    s.phys_w = 0;
    s.phys_h = 0;
    s.transparent = false;
    s.busy = false;
    s.stale_damage.clear();
}

void ShmSurface::reset() {
    destroy_slot(slots_[0]);
    destroy_slot(slots_[1]);
    pending_damage_.clear();
    last_logical_w_ = 0;
    last_logical_h_ = 0;
    last_scale_120_ = 120u;
}

void ShmSurface::invalidate_all() {
    pending_damage_.add_all();
}

void ShmSurface::invalidate_rect(gfx::Rect logical_rect) {
    pending_damage_.add(logical_rect);
}

bool ShmSurface::ensure_slot(Slot &s, struct wl_shm *shm, int32_t phys_w, int32_t phys_h,
                             bool transparent) {
    if (s.buffer && s.phys_w == phys_w && s.phys_h == phys_h && s.transparent == transparent) {
        return true;
    }
    destroy_slot(s);
    if (phys_w <= 0 || phys_h <= 0 || !shm) {
        return false;
    }
    uint64_t stride = static_cast<uint64_t>(phys_w) * 4ull;
    uint64_t bytes = stride * static_cast<uint64_t>(phys_h);
    if (bytes == 0 || bytes > (256ull * 1024ull * 1024ull)) {
        return false;
    }
    int fd = create_shm_file(static_cast<size_t>(bytes));
    if (fd < 0) {
        return false;
    }
    void *mem = mmap(nullptr, static_cast<size_t>(bytes), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return false;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, static_cast<int32_t>(bytes));
    if (!pool) {
        munmap(mem, static_cast<size_t>(bytes));
        close(fd);
        return false;
    }
    uint32_t fmt = transparent ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
    struct wl_buffer *buf =
        wl_shm_pool_create_buffer(pool, 0, phys_w, phys_h, static_cast<int32_t>(stride), fmt);
    if (!buf) {
        wl_shm_pool_destroy(pool);
        munmap(mem, static_cast<size_t>(bytes));
        close(fd);
        return false;
    }
    wl_buffer_add_listener(buf, &SHM_BUFFER_LISTENER, this);

    s.pool = pool;
    s.buffer = buf;
    s.fd = fd;
    s.pixels = static_cast<uint32_t *>(mem);
    s.byte_size = static_cast<size_t>(bytes);
    s.phys_w = phys_w;
    s.phys_h = phys_h;
    s.transparent = transparent;
    s.busy = false;
    s.stale_damage.add_all();
    return true;
}

void ShmSurface::on_buffer_released(struct wl_buffer *buf) {
    for (int i = 0; i < 2; i++) {
        if (slots_[i].buffer == buf) {
            slots_[i].busy = false;
            break;
        }
    }
}

bool ShmSurface::commit(struct wl_compositor *compositor, struct wl_shm *shm,
                        struct wp_viewporter *viewporter, struct wl_surface *surface,
                        struct wp_viewport **viewport_io, int32_t logical_w, int32_t logical_h,
                        uint32_t scale_120, bool transparent,
                        const Callback<void(gfx::Canvas &, gfx::Rect, uint32_t)> &paint_cb,
                        struct wl_callback **frame_cb_out, const void *frame_listener,
                        void *frame_data) {
    if (!surface || !shm || logical_w <= 0 || logical_h <= 0 || pending_damage_.empty()) {
        return false;
    }
    if (scale_120 == 0) {
        scale_120 = 120u;
    }
    int32_t phys_w = scale_to_phys(logical_w, scale_120);
    int32_t phys_h = scale_to_phys(logical_h, scale_120);
    if (phys_w < 1) phys_w = 1;
    if (phys_h < 1) phys_h = 1;

    if (logical_w != last_logical_w_ || logical_h != last_logical_h_ ||
        scale_120 != last_scale_120_) {
        pending_damage_.add_all();
        slots_[0].stale_damage.add_all();
        slots_[1].stale_damage.add_all();
        last_logical_w_ = logical_w;
        last_logical_h_ = logical_h;
        last_scale_120_ = scale_120;
    }

    int chosen = -1;
    if (!slots_[0].busy) {
        chosen = 0;
    } else if (!slots_[1].busy) {
        chosen = 1;
    } else {
        return false;
    }
    int other = 1 - chosen;
    Slot &slot = slots_[chosen];

    if (!ensure_slot(slot, shm, phys_w, phys_h, transparent)) {
        return false;
    }

    DamageTracker paint_damage;
    paint_damage.union_with(pending_damage_);
    paint_damage.union_with(slot.stale_damage);

    gfx::Rect logical_bounds{0, 0, logical_w, logical_h};
    gfx::Rect phys_bounds{0, 0, phys_w, phys_h};
    gfx::Rect paint_logical = paint_damage.bounding_rect(logical_bounds);
    gfx::Rect paint_phys =
        paint_damage.full() ? phys_bounds
                            : logical_damage_to_phys_rect(paint_logical, scale_120, phys_w, phys_h);

    if (!paint_phys.empty()) {
        if (transparent) {
            clear_rect_zero(slot.pixels, phys_w, paint_phys);
        }
        gfx::Canvas canvas(slot.pixels, phys_w, phys_h, static_cast<uint32_t>(phys_w) * 4u);
        canvas.set_clip(paint_phys);
        if (paint_cb) {
            paint_cb(canvas, paint_phys, scale_120);
        }
        if (transparent) {
            premultiply_rect(slot.pixels, phys_w, paint_phys);
        }
    }

    if (viewporter && viewport_io) {
        if (!*viewport_io) {
            *viewport_io = wp_viewporter_get_viewport(viewporter, surface);
        }
        if (*viewport_io) {
            wl_surface_set_buffer_scale(surface, 1);
            wp_viewport_set_destination(*viewport_io, logical_w, logical_h);
        }
    } else {
        int32_t int_scale = static_cast<int32_t>((scale_120 + 60u) / 120u);
        if (int_scale < 1) int_scale = 1;
        wl_surface_set_buffer_scale(surface, int_scale);
    }

    if (compositor) {
        if (!transparent) {
            struct wl_region *opaque = wl_compositor_create_region(compositor);
            if (opaque) {
                wl_region_add(opaque, 0, 0, logical_w, logical_h);
                wl_surface_set_opaque_region(surface, opaque);
                wl_region_destroy(opaque);
            }
        } else {
            wl_surface_set_opaque_region(surface, nullptr);
        }
    }

    wl_surface_attach(surface, slot.buffer, 0, 0);

    if (pending_damage_.full()) {
        wl_surface_damage_buffer(surface, 0, 0, phys_w, phys_h);
    } else {
        for (size_t i = 0; i < pending_damage_.count(); i++) {
            gfx::Rect dp =
                logical_damage_to_phys_rect(pending_damage_.rects()[i], scale_120, phys_w, phys_h);
            if (!dp.empty()) {
                wl_surface_damage_buffer(surface, dp.x, dp.y, dp.w, dp.h);
            }
        }
    }

    if (frame_cb_out && frame_listener && !*frame_cb_out) {
        *frame_cb_out = wl_surface_frame(surface);
        if (*frame_cb_out) {
            wl_callback_add_listener(
                *frame_cb_out, static_cast<const struct wl_callback_listener *>(frame_listener),
                frame_data);
        }
    }

    wl_surface_commit(surface);

    slot.busy = true;
    slot.stale_damage.clear();
    slots_[other].stale_damage.union_with(pending_damage_);
    pending_damage_.clear();
    return true;
}

/* ---------------- Window ---------------- */

void Window::cb_xdg_configure(void *data, struct xdg_surface *, uint32_t serial) {
    static_cast<Window *>(data)->handle_xdg_configure(serial);
}

void Window::cb_toplevel_configure(void *data, struct xdg_toplevel *, int32_t w, int32_t h,
                                   struct wl_array *states) {
    bool active = false, maxd = false, full = false, resz = false;
    if (states && states->data) {
        const uint32_t *s = static_cast<const uint32_t *>(states->data);
        size_t n = states->size / sizeof(uint32_t);
        for (size_t i = 0; i < n; i++) {
            if (s[i] == XDG_TOPLEVEL_STATE_ACTIVATED) active = true;
            if (s[i] == XDG_TOPLEVEL_STATE_MAXIMIZED) maxd = true;
            if (s[i] == XDG_TOPLEVEL_STATE_FULLSCREEN) full = true;
            if (s[i] == XDG_TOPLEVEL_STATE_RESIZING) resz = true;
        }
    }
    static_cast<Window *>(data)->handle_toplevel_configure(w, h, active, maxd, full, resz);
}

void Window::cb_toplevel_close(void *data, struct xdg_toplevel *) {
    static_cast<Window *>(data)->handle_toplevel_close();
}

void Window::cb_deco_configure(void *data, struct zxdg_toplevel_decoration_v1 *, uint32_t mode) {
    static_cast<Window *>(data)->handle_deco_configure(mode);
}

void Window::cb_frac_scale(void *data, struct wp_fractional_scale_v1 *, uint32_t scale) {
    static_cast<Window *>(data)->handle_preferred_scale(scale);
}

void Window::cb_frame_done(void *data, struct wl_callback *, uint32_t) {
    static_cast<Window *>(data)->handle_frame_done();
}

Window::Window(App *app, const WindowOptions &opts)
    : app_(app), surface_(nullptr), xdg_surface_(nullptr), xdg_toplevel_(nullptr),
      xdg_deco_(nullptr), viewport_(nullptr), frac_scale_(nullptr), frame_cb_(nullptr),
      width_(opts.width > 0 ? opts.width : 640), height_(opts.height > 0 ? opts.height : 480),
      pending_w_(0), pending_h_(0), min_width_(opts.min_width > 0 ? opts.min_width : 0),
      min_height_(opts.min_height > 0 ? opts.min_height : 0), max_width_(0), max_height_(0),
      scale_120_(120u), title_(opts.title ? opts.title : ""), transparent_(opts.transparent),
      wants_ssd_(!opts.client_side_decorations), configured_(false), activated_(false),
      maximized_(false), fullscreen_(false), resizing_(false), pending_activated_(false),
      pending_maximized_(false), pending_fullscreen_(false), pending_resizing_(false),
      ssd_(!opts.client_side_decorations && app && app->deco_mgr_ != nullptr), closed_(false),
      frame_pending_(false), csd_client_entered_(false), csd_hover_(CSD_BTN_NONE),
      csd_pressed_(CSD_BTN_NONE), frames_committed_(0) {}

Window::~Window() {
    destroy_wayland_objects();
}

bool Window::create_wayland_objects(const WindowOptions &opts) {
    if (!app_ || !app_->compositor_ || !app_->wm_base_) {
        return false;
    }

    static struct xdg_surface_listener xdg_surf_listener;
    xdg_surf_listener.configure = &Window::cb_xdg_configure;

    static struct xdg_toplevel_listener toplevel_listener;
    toplevel_listener.configure = &Window::cb_toplevel_configure;
    toplevel_listener.close = &Window::cb_toplevel_close;
    toplevel_listener.configure_bounds = on_toplevel_configure_bounds;
    toplevel_listener.wm_capabilities = on_toplevel_wm_capabilities;

    static struct zxdg_toplevel_decoration_v1_listener deco_listener;
    deco_listener.configure = &Window::cb_deco_configure;

    static struct wp_fractional_scale_v1_listener frac_listener;
    frac_listener.preferred_scale = &Window::cb_frac_scale;

    surface_ = wl_compositor_create_surface(app_->compositor_);
    if (!surface_) {
        return false;
    }
    xdg_surface_ = xdg_wm_base_get_xdg_surface(app_->wm_base_, surface_);
    if (!xdg_surface_) {
        destroy_wayland_objects();
        return false;
    }
    xdg_surface_add_listener(xdg_surface_, &xdg_surf_listener, this);

    xdg_toplevel_ = xdg_surface_get_toplevel(xdg_surface_);
    if (!xdg_toplevel_) {
        destroy_wayland_objects();
        return false;
    }
    xdg_toplevel_add_listener(xdg_toplevel_, &toplevel_listener, this);

    if (opts.title) {
        xdg_toplevel_set_title(xdg_toplevel_, opts.title);
    }
    if (opts.app_id) {
        xdg_toplevel_set_app_id(xdg_toplevel_, opts.app_id);
    }
    if (opts.min_width > 0 || opts.min_height > 0) {
        sync_size_limits();
    }

    if (app_->deco_mgr_) {
        xdg_deco_ =
            zxdg_decoration_manager_v1_get_toplevel_decoration(app_->deco_mgr_, xdg_toplevel_);
        if (xdg_deco_) {
            zxdg_toplevel_decoration_v1_add_listener(xdg_deco_, &deco_listener, this);
            uint32_t mode = opts.client_side_decorations
                                ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE
                                : ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
            zxdg_toplevel_decoration_v1_set_mode(xdg_deco_, mode);
        }
    }

    if (app_->frac_scale_mgr_) {
        frac_scale_ =
            wp_fractional_scale_manager_v1_get_fractional_scale(app_->frac_scale_mgr_, surface_);
        if (frac_scale_) {
            wp_fractional_scale_v1_add_listener(frac_scale_, &frac_listener, this);
        }
    }

    wl_surface_commit(surface_);
    return true;
}

void Window::destroy_wayland_objects() {
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    frame_pending_ = false;
    shm_.reset();
    if (frac_scale_) {
        wp_fractional_scale_v1_destroy(frac_scale_);
        frac_scale_ = nullptr;
    }
    if (viewport_) {
        wp_viewport_destroy(viewport_);
        viewport_ = nullptr;
    }
    if (xdg_deco_) {
        zxdg_toplevel_decoration_v1_destroy(xdg_deco_);
        xdg_deco_ = nullptr;
    }
    if (xdg_toplevel_) {
        xdg_toplevel_destroy(xdg_toplevel_);
        xdg_toplevel_ = nullptr;
    }
    if (xdg_surface_) {
        xdg_surface_destroy(xdg_surface_);
        xdg_surface_ = nullptr;
    }
    if (surface_) {
        wl_surface_destroy(surface_);
        surface_ = nullptr;
    }
}

void Window::set_title(const char *title) {
    title_ = title ? title : "";
    if (xdg_toplevel_ && title) {
        xdg_toplevel_set_title(xdg_toplevel_, title);
    }
    invalidate_chrome();
}

void Window::set_app_id(const char *app_id) {
    if (xdg_toplevel_ && app_id) {
        xdg_toplevel_set_app_id(xdg_toplevel_, app_id);
    }
}

void Window::set_min_size(int32_t w, int32_t h) {
    min_width_ = w > 0 ? w : 0;
    min_height_ = h > 0 ? h : 0;
    sync_size_limits();
}

void Window::set_max_size(int32_t w, int32_t h) {
    max_width_ = w > 0 ? w : 0;
    max_height_ = h > 0 ? h : 0;
    sync_size_limits();
}

void Window::sync_size_limits() {
    if (!xdg_toplevel_) {
        return;
    }
    int32_t inset = csd_top_inset();
    int32_t mh = (min_height_ > 0) ? (min_height_ + inset) : (inset > 0 ? inset + 1 : 0);
    if (min_width_ > 0 || min_height_ > 0) {
        xdg_toplevel_set_min_size(xdg_toplevel_, min_width_, mh);
    }
    if (max_width_ > 0 || max_height_ > 0) {
        int32_t xh = (max_height_ > 0) ? (max_height_ + inset) : 0;
        xdg_toplevel_set_max_size(xdg_toplevel_, max_width_, xh);
    }
}

void Window::invalidate_chrome() {
    if (has_auto_csd() && width_ > 0) {
        shm_.invalidate_rect(gfx::Rect{0, 0, width_, CSD_TITLEBAR_HEIGHT});
    }
}

void Window::set_maximized(bool maximized) {
    if (!xdg_toplevel_) {
        return;
    }
    if (maximized) {
        xdg_toplevel_set_maximized(xdg_toplevel_);
    } else {
        xdg_toplevel_unset_maximized(xdg_toplevel_);
    }
}

void Window::set_fullscreen(bool fullscreen) {
    if (!xdg_toplevel_) {
        return;
    }
    if (fullscreen) {
        xdg_toplevel_set_fullscreen(xdg_toplevel_, nullptr);
    } else {
        xdg_toplevel_unset_fullscreen(xdg_toplevel_);
    }
}

void Window::set_minimized() {
    if (xdg_toplevel_) {
        xdg_toplevel_set_minimized(xdg_toplevel_);
    }
}

void Window::start_interactive_move(uint32_t serial) {
    if (xdg_toplevel_ && app_ && app_->seat_) {
        xdg_toplevel_move(xdg_toplevel_, app_->seat_, serial);
    }
}

void Window::start_interactive_resize(uint32_t serial, uint32_t edges) {
    if (xdg_toplevel_ && app_ && app_->seat_) {
        xdg_toplevel_resize(xdg_toplevel_, app_->seat_, serial, edges);
    }
}

void Window::invalidate() {
    shm_.invalidate_all();
}

void Window::invalidate_rect(gfx::Rect logical_rect) {
    if (has_auto_csd()) {
        logical_rect.y += csd_top_inset();
    }
    shm_.invalidate_rect(logical_rect);
}

void Window::present_if_needed() {
    if (!configured_ || closed_ || frame_pending_ || !shm_.has_damage() || !app_) {
        return;
    }
    static struct wl_callback_listener frame_listener;
    frame_listener.done = &Window::cb_frame_done;

    int32_t inset = csd_top_inset();
    if (inset == 0) {
        if (shm_.commit(app_->compositor_, app_->shm_, app_->viewporter_, surface_, &viewport_,
                        width_, height_, scale_120_, transparent_, on_paint, &frame_cb_,
                        &frame_listener, this)) {
            frame_pending_ = (frame_cb_ != nullptr);
            frames_committed_++;
        }
        return;
    }

    int32_t surf_h = height_ + inset;
    if (xdg_surface_) {
        xdg_surface_set_window_geometry(xdg_surface_, 0, 0, width_, surf_h);
    }
    Callback<void(gfx::Canvas &, gfx::Rect, uint32_t)> csd_paint =
        [this, inset](gfx::Canvas &canvas, gfx::Rect dirty_phys, uint32_t scale_120) {
            int32_t phys_top = scale_to_phys(inset, scale_120);
            if (phys_top > canvas.height()) {
                phys_top = canvas.height();
            }
            if (dirty_phys.y < phys_top) {
                paint_csd_titlebar(canvas, scale_120);
            }
            if (on_paint && phys_top < canvas.height() && dirty_phys.bottom() > phys_top) {
                gfx::Rect client_area{0, phys_top, canvas.width(), canvas.height() - phys_top};
                gfx::Rect client_dirty = dirty_phys.intersect(client_area);
                if (!client_dirty.empty()) {
                    client_dirty.y -= phys_top;
                    uint32_t *client_px = canvas.pixels() +
                                          static_cast<size_t>(phys_top) *
                                              static_cast<size_t>(canvas.width());
                    gfx::Canvas client_canvas(client_px, canvas.width(),
                                              canvas.height() - phys_top, canvas.stride_bytes());
                    client_canvas.set_clip(client_dirty);
                    on_paint(client_canvas, client_dirty, scale_120);
                }
            }
            if (!maximized_) {
                canvas.set_clip(dirty_phys);
                paint_csd_border(canvas, scale_120);
            }
        };

    if (shm_.commit(app_->compositor_, app_->shm_, app_->viewporter_, surface_, &viewport_, width_,
                    surf_h, scale_120_, transparent_, csd_paint, &frame_cb_, &frame_listener,
                    this)) {
        frame_pending_ = (frame_cb_ != nullptr);
        frames_committed_++;
    }
}

void Window::handle_xdg_configure(uint32_t serial) {
    xdg_surface_ack_configure(xdg_surface_, serial);
    int32_t old_inset = csd_top_inset();
    bool old_maximized = maximized_;
    bool focus_changed = (pending_activated_ != activated_);
    activated_ = pending_activated_;
    maximized_ = pending_maximized_;
    fullscreen_ = pending_fullscreen_;
    resizing_ = pending_resizing_;
    int32_t new_inset = csd_top_inset();

    bool resized = false;
    if (pending_w_ > 0 && pending_h_ > 0) {
        int32_t cw = pending_w_;
        int32_t ch = pending_h_ - new_inset;
        if (ch < 1) {
            ch = 1;
        }
        if (cw != width_ || ch != height_) {
            width_ = cw;
            height_ = ch;
            resized = true;
        }
    }
    bool first_cfg = !configured_;
    configured_ = true;

    if (old_inset != new_inset) {
        sync_size_limits();
    }
    if ((resized || first_cfg) && on_resize) {
        on_resize(ResizeEvent{width_, height_, scale_120_});
    }
    if (focus_changed && on_focus) {
        on_focus(activated_);
    }
    if (first_cfg || resized || old_inset != new_inset || old_maximized != maximized_) {
        shm_.invalidate_all();
    } else if (focus_changed && has_auto_csd()) {
        invalidate_chrome();
    }
}

void Window::handle_toplevel_configure(int32_t w, int32_t h, bool active, bool maxd, bool full,
                                       bool resz) {
    pending_w_ = w;
    pending_h_ = h;
    pending_activated_ = active;
    pending_maximized_ = maxd;
    pending_fullscreen_ = full;
    pending_resizing_ = resz;
}

void Window::handle_toplevel_close() {
    if (on_close_request && !on_close_request()) {
        return;
    }
    closed_ = true;
    if (on_close) {
        on_close();
    }
}

void Window::handle_deco_configure(uint32_t mode) {
    int32_t old_inset = csd_top_inset();
    ssd_ = (mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    if (old_inset != csd_top_inset()) {
        sync_size_limits();
        shm_.invalidate_all();
    }
}

uint8_t Window::hit_test_csd_button(int32_t x, int32_t y) const {
    if (!has_auto_csd() || y < 0 || y >= CSD_TITLEBAR_HEIGHT || x < 0 || x >= width_) {
        return CSD_BTN_NONE;
    }
    int32_t from_right = width_ - x;
    if (from_right <= CSD_BUTTON_WIDTH && width_ >= CSD_BUTTON_WIDTH) {
        return CSD_BTN_CLOSE;
    }
    if (from_right <= CSD_BUTTON_WIDTH * 2 && width_ >= CSD_BUTTON_WIDTH * 2) {
        return CSD_BTN_MAXIMIZE;
    }
    if (from_right <= CSD_BUTTON_WIDTH * 3 && width_ >= CSD_BUTTON_WIDTH * 3) {
        return CSD_BTN_MINIMIZE;
    }
    return CSD_BTN_NONE;
}

uint32_t Window::hit_test_csd_resize(int32_t x, int32_t y) const {
    if (!has_auto_csd() || maximized_) {
        return 0u;
    }
    int32_t surf_w = width_;
    int32_t surf_h = height_ + CSD_TITLEBAR_HEIGHT;
    bool on_left = x >= 0 && x < CSD_RESIZE_EDGE;
    bool on_right = x >= surf_w - CSD_RESIZE_EDGE && x < surf_w;
    bool on_top = y >= 0 && y < CSD_RESIZE_EDGE;
    bool on_bottom = y >= surf_h - CSD_RESIZE_EDGE && y < surf_h;
    if (!on_left && !on_right && !on_top && !on_bottom) {
        return 0u;
    }
    bool near_left = x < CSD_RESIZE_CORNER;
    bool near_right = x >= surf_w - CSD_RESIZE_CORNER;
    bool near_top = y < CSD_RESIZE_CORNER;
    bool near_bottom = y >= surf_h - CSD_RESIZE_CORNER;

    uint32_t edges = 0u;
    if (on_top || ((on_left || on_right) && near_top)) {
        edges |= XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    } else if (on_bottom || ((on_left || on_right) && near_bottom)) {
        edges |= XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    }
    if (on_left || ((on_top || on_bottom) && near_left)) {
        edges |= XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
    } else if (on_right || ((on_top || on_bottom) && near_right)) {
        edges |= XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
    }
    return edges;
}

void Window::paint_csd_titlebar(gfx::Canvas &canvas, uint32_t scale_120) {
    int32_t width = canvas.width();
    int32_t h = scale_to_phys(CSD_TITLEBAR_HEIGHT, scale_120);
    if (width <= 0 || h <= 0) {
        return;
    }
    if (h > canvas.height()) {
        h = canvas.height();
    }

    gfx::Color bg = activated_ ? CSD_BG_ACTIVE : CSD_BG_INACTIVE;
    gfx::Color sep = activated_ ? CSD_SEP_ACTIVE : CSD_SEP_INACTIVE;
    gfx::Color text_col = activated_ ? CSD_TEXT_ACTIVE : CSD_TEXT_INACTIVE;
    gfx::Color icon_col = activated_ ? CSD_ICON_ACTIVE : CSD_ICON_INACTIVE;

    int32_t sep_h = scale_to_phys(1, scale_120);
    if (sep_h < 1) sep_h = 1;
    int32_t btn_w = scale_to_phys(CSD_BUTTON_WIDTH, scale_120);
    int32_t stroke = scale_to_phys(1, scale_120);
    if (stroke < 1) stroke = 1;
    int32_t half_icon = scale_to_phys(5, scale_120);
    if (half_icon < 3) half_icon = 3;

    canvas.fill_rect(gfx::Rect{0, 0, width, h - sep_h}, bg);
    canvas.fill_rect(gfx::Rect{0, h - sep_h, width, sep_h}, sep);

    int32_t buttons_left = width;
    if (width >= btn_w) {
        int32_t bx = width - btn_w;
        buttons_left = bx;
        if (csd_hover_ == CSD_BTN_CLOSE) {
            canvas.fill_rect(gfx::Rect{bx, 0, btn_w, h - sep_h}, CSD_CLOSE_HOVER);
        }
        gfx::Color ccol = (csd_hover_ == CSD_BTN_CLOSE) ? CSD_ICON_WHITE : icon_col;
        int32_t cx = bx + btn_w / 2;
        int32_t cy = (h - sep_h) / 2;
        for (int32_t s = 0; s < stroke; s++) {
            canvas.draw_line_aa(cx - half_icon + s, cy - half_icon, cx + half_icon + s,
                                cy + half_icon, ccol);
            canvas.draw_line_aa(cx - half_icon + s, cy + half_icon, cx + half_icon + s,
                                cy - half_icon, ccol);
        }
    }
    if (width >= btn_w * 2) {
        int32_t bx = width - btn_w * 2;
        buttons_left = bx;
        if (csd_hover_ == CSD_BTN_MAXIMIZE) {
            canvas.fill_rect(gfx::Rect{bx, 0, btn_w, h - sep_h}, CSD_BTN_HOVER);
        }
        int32_t cx = bx + btn_w / 2;
        int32_t cy = (h - sep_h) / 2;
        if (maximized_) {
            int32_t sq = scale_to_phys(8, scale_120);
            int32_t off3 = scale_to_phys(3, scale_120);
            canvas.stroke_rect(gfx::Rect{cx - off3, cy - half_icon, sq, sq}, stroke, icon_col);
            canvas.fill_rect(gfx::Rect{cx - half_icon, cy - off3, sq, sq},
                             csd_hover_ == CSD_BTN_MAXIMIZE ? CSD_BTN_HOVER : bg);
            canvas.stroke_rect(gfx::Rect{cx - half_icon, cy - off3, sq, sq}, stroke, icon_col);
        } else {
            canvas.stroke_rect(gfx::Rect{cx - half_icon, cy - half_icon, half_icon * 2,
                                         half_icon * 2},
                               stroke, icon_col);
        }
    }
    if (width >= btn_w * 3) {
        int32_t bx = width - btn_w * 3;
        buttons_left = bx;
        if (csd_hover_ == CSD_BTN_MINIMIZE) {
            canvas.fill_rect(gfx::Rect{bx, 0, btn_w, h - sep_h}, CSD_BTN_HOVER);
        }
        int32_t cx = bx + btn_w / 2;
        int32_t cy = (h - sep_h) / 2;
        canvas.fill_rect(gfx::Rect{cx - half_icon, cy, half_icon * 2, stroke}, icon_col);
    }

    const gfx::Font *f = ui::fonts().get(FontRole::SemiBold, 13u, scale_120);
    int32_t pad_left = scale_to_phys(12, scale_120);
    int32_t pad_gap = scale_to_phys(18, scale_120);
    if (f && !title_.empty() && buttons_left > pad_gap + 2) {
        gfx::Rect prev_clip = canvas.clip();
        canvas.intersect_clip(gfx::Rect{pad_left, 0, buttons_left - pad_gap, h - sep_h});
        int32_t ty = (h - sep_h - f->line_height()) / 2;
        if (ty < 2) {
            ty = 2;
        }
        f->draw_text(canvas, pad_left, ty, title_.c_str(), text_col);
        canvas.set_clip(prev_clip);
    }
}

void Window::paint_csd_border(gfx::Canvas &canvas, uint32_t scale_120) {
    int32_t b = scale_to_phys(1, scale_120);
    if (b < 1) b = 1;
    gfx::Color col = activated_ ? CSD_BORDER_ACTIVE : CSD_BORDER_INACTIVE;
    canvas.stroke_rect(canvas.bounds(), b, col);
}

void Window::handle_pointer(const PointerEvent &ev) {
    if (!has_auto_csd()) {
        if (on_pointer) {
            on_pointer(ev);
        }
        return;
    }

    int32_t inset = csd_top_inset();
    if (ev.kind == PointerEventKind::Leave) {
        if (csd_hover_ != CSD_BTN_NONE) {
            csd_hover_ = CSD_BTN_NONE;
            invalidate_chrome();
        }
        csd_pressed_ = CSD_BTN_NONE;
        if (csd_client_entered_) {
            csd_client_entered_ = false;
            if (on_pointer) {
                PointerEvent cev = ev;
                cev.y -= inset;
                on_pointer(cev);
            }
        }
        return;
    }

    uint32_t resize_edges = hit_test_csd_resize(ev.x, ev.y);
    bool in_chrome = (ev.y < inset);

    if (in_chrome) {
        if (csd_client_entered_) {
            csd_client_entered_ = false;
            if (on_pointer) {
                PointerEvent leave_ev = ev;
                leave_ev.kind = PointerEventKind::Leave;
                leave_ev.y = 0;
                on_pointer(leave_ev);
            }
        }
        uint8_t hit_btn = hit_test_csd_button(ev.x, ev.y);
        if (hit_btn != csd_hover_) {
            csd_hover_ = hit_btn;
            invalidate_chrome();
        }
        if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
            if (hit_btn != CSD_BTN_NONE) {
                csd_pressed_ = hit_btn;
            } else if (resize_edges != 0u) {
                start_interactive_resize(ev.serial, resize_edges);
            } else if (ev.click_count == 2) {
                set_maximized(!maximized_);
            } else {
                start_interactive_move(ev.serial);
            }
        } else if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
            uint8_t pressed = csd_pressed_;
            csd_pressed_ = CSD_BTN_NONE;
            if (pressed != CSD_BTN_NONE && pressed == hit_btn) {
                if (pressed == CSD_BTN_CLOSE) {
                    handle_toplevel_close();
                    return;
                }
                if (pressed == CSD_BTN_MAXIMIZE) {
                    set_maximized(!maximized_);
                } else if (pressed == CSD_BTN_MINIMIZE) {
                    set_minimized();
                }
            }
        }
        return;
    }

    if (csd_hover_ != CSD_BTN_NONE) {
        csd_hover_ = CSD_BTN_NONE;
        invalidate_chrome();
    }
    if (ev.kind == PointerEventKind::Up && csd_pressed_ != CSD_BTN_NONE) {
        csd_pressed_ = CSD_BTN_NONE;
        return;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left &&
        resize_edges != 0u) {
        start_interactive_resize(ev.serial, resize_edges);
        return;
    }

    PointerEvent cev = ev;
    cev.y -= inset;
    if (!csd_client_entered_ && cev.kind == PointerEventKind::Motion) {
        csd_client_entered_ = true;
        if (on_pointer) {
            PointerEvent enter_ev = cev;
            enter_ev.kind = PointerEventKind::Enter;
            on_pointer(enter_ev);
        }
    } else if (cev.kind == PointerEventKind::Enter) {
        csd_client_entered_ = true;
    }
    if (on_pointer) {
        on_pointer(cev);
    }
}

void Window::handle_wheel(const WheelEvent &ev) {
    if (!has_auto_csd()) {
        if (on_wheel) {
            on_wheel(ev);
        }
        return;
    }
    int32_t inset = csd_top_inset();
    if (ev.y < inset) {
        return;
    }
    WheelEvent cev = ev;
    cev.y -= inset;
    if (on_wheel) {
        on_wheel(cev);
    }
}

void Window::handle_preferred_scale(uint32_t scale_120) {
    if (scale_120 == 0 || scale_120 == scale_120_) {
        return;
    }
    scale_120_ = scale_120;
    shm_.invalidate_all();
    if (configured_ && on_resize) {
        on_resize(ResizeEvent{width_, height_, scale_120_});
    }
}

void Window::handle_frame_done() {
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    frame_pending_ = false;
    if (on_frame) {
        on_frame();
    }
}

/* ---------------- Popup ---------------- */

void Popup::cb_xdg_configure(void *data, struct xdg_surface *, uint32_t serial) {
    static_cast<Popup *>(data)->handle_xdg_configure(serial);
}

void Popup::cb_popup_configure(void *data, struct xdg_popup *, int32_t x, int32_t y, int32_t w,
                               int32_t h) {
    static_cast<Popup *>(data)->handle_popup_configure(x, y, w, h);
}

void Popup::cb_popup_done(void *data, struct xdg_popup *) {
    static_cast<Popup *>(data)->handle_popup_done();
}

void Popup::cb_frac_scale(void *data, struct wp_fractional_scale_v1 *, uint32_t scale) {
    static_cast<Popup *>(data)->handle_preferred_scale(scale);
}

void Popup::cb_frame_done(void *data, struct wl_callback *, uint32_t) {
    static_cast<Popup *>(data)->handle_frame_done();
}

Popup::Popup(App *app, const PopupOptions &opts)
    : app_(app), surface_(nullptr), xdg_surface_(nullptr), xdg_popup_(nullptr), viewport_(nullptr),
      frac_scale_(nullptr), frame_cb_(nullptr), x_(0), y_(0),
      width_(opts.width > 0 ? opts.width : 120), height_(opts.height > 0 ? opts.height : 80),
      pending_x_(0), pending_y_(0), pending_w_(0), pending_h_(0), scale_120_(120u),
      transparent_(opts.transparent), configured_(false), dismissed_(false), frame_pending_(false) {
    if (opts.parent_window) {
        scale_120_ = opts.parent_window->scale_120();
    } else if (opts.parent_popup) {
        scale_120_ = opts.parent_popup->scale_120();
    }
}

Popup::~Popup() {
    destroy_wayland_objects();
}

bool Popup::create_wayland_objects(const PopupOptions &opts) {
    if (!app_ || !app_->compositor_ || !app_->wm_base_) {
        return false;
    }
    struct xdg_surface *parent_xdg = nullptr;
    if (opts.parent_popup) {
        parent_xdg = opts.parent_popup->xdg_surface_;
    } else if (opts.parent_window) {
        parent_xdg = opts.parent_window->xdg_surface_;
    }
    if (!parent_xdg) {
        return false;
    }

    static struct xdg_surface_listener xdg_surf_listener;
    xdg_surf_listener.configure = &Popup::cb_xdg_configure;

    static struct xdg_popup_listener popup_listener;
    popup_listener.configure = &Popup::cb_popup_configure;
    popup_listener.popup_done = &Popup::cb_popup_done;
    popup_listener.repositioned = on_popup_repositioned;

    static struct wp_fractional_scale_v1_listener frac_listener;
    frac_listener.preferred_scale = &Popup::cb_frac_scale;

    surface_ = wl_compositor_create_surface(app_->compositor_);
    if (!surface_) {
        return false;
    }
    xdg_surface_ = xdg_wm_base_get_xdg_surface(app_->wm_base_, surface_);
    if (!xdg_surface_) {
        destroy_wayland_objects();
        return false;
    }
    xdg_surface_add_listener(xdg_surface_, &xdg_surf_listener, this);

    struct xdg_positioner *pos = xdg_wm_base_create_positioner(app_->wm_base_);
    if (!pos) {
        destroy_wayland_objects();
        return false;
    }
    xdg_positioner_set_size(pos, width_, height_);
    int32_t aw = opts.anchor_rect.w > 0 ? opts.anchor_rect.w : 1;
    int32_t ah = opts.anchor_rect.h > 0 ? opts.anchor_rect.h : 1;
    int32_t ay = opts.anchor_rect.y;
    if (!opts.parent_popup && opts.parent_window) {
        ay += opts.parent_window->csd_top_inset();
    }
    xdg_positioner_set_anchor_rect(pos, opts.anchor_rect.x, ay, aw, ah);
    xdg_positioner_set_anchor(pos, opts.anchor);
    xdg_positioner_set_gravity(pos, opts.gravity);
    xdg_positioner_set_constraint_adjustment(pos, opts.constraint_adjustment);
    xdg_positioner_set_offset(pos, opts.offset_x, opts.offset_y);

    xdg_popup_ = xdg_surface_get_popup(xdg_surface_, parent_xdg, pos);
    xdg_positioner_destroy(pos);
    if (!xdg_popup_) {
        destroy_wayland_objects();
        return false;
    }
    xdg_popup_add_listener(xdg_popup_, &popup_listener, this);

    if (opts.grab && app_->seat_ && app_->last_input_serial_ != 0) {
        xdg_popup_grab(xdg_popup_, app_->seat_, app_->last_input_serial_);
    }

    if (app_->frac_scale_mgr_) {
        frac_scale_ =
            wp_fractional_scale_manager_v1_get_fractional_scale(app_->frac_scale_mgr_, surface_);
        if (frac_scale_) {
            wp_fractional_scale_v1_add_listener(frac_scale_, &frac_listener, this);
        }
    }

    wl_surface_commit(surface_);
    return true;
}

void Popup::destroy_wayland_objects() {
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    frame_pending_ = false;
    shm_.reset();
    if (frac_scale_) {
        wp_fractional_scale_v1_destroy(frac_scale_);
        frac_scale_ = nullptr;
    }
    if (viewport_) {
        wp_viewport_destroy(viewport_);
        viewport_ = nullptr;
    }
    if (xdg_popup_) {
        xdg_popup_destroy(xdg_popup_);
        xdg_popup_ = nullptr;
    }
    if (xdg_surface_) {
        xdg_surface_destroy(xdg_surface_);
        xdg_surface_ = nullptr;
    }
    if (surface_) {
        wl_surface_destroy(surface_);
        surface_ = nullptr;
    }
}

void Popup::invalidate() {
    shm_.invalidate_all();
}

void Popup::invalidate_rect(gfx::Rect logical_rect) {
    shm_.invalidate_rect(logical_rect);
}

void Popup::present_if_needed() {
    if (!configured_ || dismissed_ || frame_pending_ || !shm_.has_damage() || !app_) {
        return;
    }
    static struct wl_callback_listener frame_listener;
    frame_listener.done = &Popup::cb_frame_done;

    if (shm_.commit(app_->compositor_, app_->shm_, app_->viewporter_, surface_, &viewport_, width_,
                    height_, scale_120_, transparent_, on_paint, &frame_cb_, &frame_listener,
                    this)) {
        frame_pending_ = (frame_cb_ != nullptr);
    }
}

void Popup::handle_xdg_configure(uint32_t serial) {
    xdg_surface_ack_configure(xdg_surface_, serial);
    x_ = pending_x_;
    y_ = pending_y_;
    if (pending_w_ > 0 && pending_h_ > 0) {
        width_ = pending_w_;
        height_ = pending_h_;
    }
    configured_ = true;
    shm_.invalidate_all();
}

void Popup::handle_popup_configure(int32_t x, int32_t y, int32_t w, int32_t h) {
    pending_x_ = x;
    pending_y_ = y;
    pending_w_ = w;
    pending_h_ = h;
}

void Popup::handle_popup_done() {
    dismissed_ = true;
    if (on_dismiss) {
        on_dismiss();
    }
}

void Popup::handle_preferred_scale(uint32_t scale_120) {
    if (scale_120 == 0 || scale_120 == scale_120_) {
        return;
    }
    scale_120_ = scale_120;
    shm_.invalidate_all();
}

void Popup::handle_frame_done() {
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    frame_pending_ = false;
}

/* ---------------- LayerSurface ---------------- */

void LayerSurface::cb_layer_configure(void *data, struct zwlr_layer_surface_v1 *, uint32_t serial,
                                      uint32_t w, uint32_t h) {
    static_cast<LayerSurface *>(data)->handle_configure(serial, w, h);
}

void LayerSurface::cb_layer_closed(void *data, struct zwlr_layer_surface_v1 *) {
    static_cast<LayerSurface *>(data)->handle_closed();
}

void LayerSurface::cb_frac_scale(void *data, struct wp_fractional_scale_v1 *, uint32_t scale) {
    static_cast<LayerSurface *>(data)->handle_preferred_scale(scale);
}

void LayerSurface::cb_frame_done(void *data, struct wl_callback *, uint32_t) {
    static_cast<LayerSurface *>(data)->handle_frame_done();
}

LayerSurface::LayerSurface(App *app, const LayerSurfaceOptions &opts)
    : app_(app), surface_(nullptr), layer_surface_(nullptr), viewport_(nullptr),
      frac_scale_(nullptr), frame_cb_(nullptr), width_(opts.width > 0 ? opts.width : 0),
      height_(opts.height > 0 ? opts.height : 0), scale_120_(120u), transparent_(opts.transparent),
      configured_(false), closed_(false), frame_pending_(false), frames_committed_(0) {}

LayerSurface::~LayerSurface() {
    destroy_wayland_objects();
}

bool LayerSurface::create_wayland_objects(const LayerSurfaceOptions &opts) {
    if (!app_ || !app_->compositor_ || !app_->layer_shell_) {
        return false;
    }
    surface_ = wl_compositor_create_surface(app_->compositor_);
    if (!surface_) {
        return false;
    }
    struct wl_output *target_out = nullptr;
    if (opts.bind_output && opts.output_index < app_->outputs_.size() &&
        app_->outputs_[opts.output_index]) {
        target_out = app_->outputs_[opts.output_index]->output;
    }
    layer_surface_ = zwlr_layer_shell_v1_get_layer_surface(
        app_->layer_shell_, surface_, target_out, static_cast<uint32_t>(opts.layer),
        opts.ns ? opts.ns : "brisa-shell");
    if (!layer_surface_) {
        destroy_wayland_objects();
        return false;
    }

    static struct zwlr_layer_surface_v1_listener ls_listener;
    ls_listener.configure = &LayerSurface::cb_layer_configure;
    ls_listener.closed = &LayerSurface::cb_layer_closed;
    zwlr_layer_surface_v1_add_listener(layer_surface_, &ls_listener, this);

    zwlr_layer_surface_v1_set_size(layer_surface_,
                                   opts.width > 0 ? static_cast<uint32_t>(opts.width) : 0u,
                                   opts.height > 0 ? static_cast<uint32_t>(opts.height) : 0u);
    zwlr_layer_surface_v1_set_anchor(layer_surface_, opts.anchor);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_surface_, opts.exclusive_zone);
    zwlr_layer_surface_v1_set_margin(layer_surface_, opts.margin_top, opts.margin_right,
                                     opts.margin_bottom, opts.margin_left);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_surface_,
                                                     static_cast<uint32_t>(opts.keyboard));

    if (app_->frac_scale_mgr_) {
        frac_scale_ =
            wp_fractional_scale_manager_v1_get_fractional_scale(app_->frac_scale_mgr_, surface_);
        if (frac_scale_) {
            static struct wp_fractional_scale_v1_listener fs_listener;
            fs_listener.preferred_scale = &LayerSurface::cb_frac_scale;
            wp_fractional_scale_v1_add_listener(frac_scale_, &fs_listener, this);
        }
    }

    wl_surface_commit(surface_);
    return true;
}

void LayerSurface::destroy_wayland_objects() {
    shm_.reset();
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    if (frac_scale_) {
        wp_fractional_scale_v1_destroy(frac_scale_);
        frac_scale_ = nullptr;
    }
    if (viewport_) {
        wp_viewport_destroy(viewport_);
        viewport_ = nullptr;
    }
    if (layer_surface_) {
        zwlr_layer_surface_v1_destroy(layer_surface_);
        layer_surface_ = nullptr;
    }
    if (surface_) {
        wl_surface_destroy(surface_);
        surface_ = nullptr;
    }
    frame_pending_ = false;
}

void LayerSurface::set_size(int32_t w, int32_t h) {
    if (layer_surface_) {
        zwlr_layer_surface_v1_set_size(layer_surface_, w > 0 ? static_cast<uint32_t>(w) : 0u,
                                       h > 0 ? static_cast<uint32_t>(h) : 0u);
    }
}

void LayerSurface::set_anchor(uint32_t anchor) {
    if (layer_surface_) {
        zwlr_layer_surface_v1_set_anchor(layer_surface_, anchor);
    }
}

void LayerSurface::set_exclusive_zone(int32_t zone) {
    if (layer_surface_) {
        zwlr_layer_surface_v1_set_exclusive_zone(layer_surface_, zone);
    }
}

void LayerSurface::set_margin(int32_t top, int32_t right, int32_t bottom, int32_t left) {
    if (layer_surface_) {
        zwlr_layer_surface_v1_set_margin(layer_surface_, top, right, bottom, left);
    }
}

void LayerSurface::set_keyboard(LayerKeyboard mode) {
    if (layer_surface_) {
        zwlr_layer_surface_v1_set_keyboard_interactivity(layer_surface_,
                                                         static_cast<uint32_t>(mode));
    }
}

void LayerSurface::set_layer(Layer layer) {
    if (layer_surface_) {
        zwlr_layer_surface_v1_set_layer(layer_surface_, static_cast<uint32_t>(layer));
    }
}

void LayerSurface::set_input_passthrough(bool passthrough) {
    if (!surface_ || !app_ || !app_->compositor_) {
        return;
    }
    if (passthrough) {
        struct wl_region *empty = wl_compositor_create_region(app_->compositor_);
        if (empty) {
            wl_surface_set_input_region(surface_, empty);
            wl_region_destroy(empty);
        }
    } else {
        wl_surface_set_input_region(surface_, nullptr);
    }
}

void LayerSurface::commit_config() {
    if (surface_) {
        wl_surface_commit(surface_);
    }
}

void LayerSurface::invalidate() {
    shm_.invalidate_all();
}

void LayerSurface::invalidate_rect(gfx::Rect logical_rect) {
    shm_.invalidate_rect(logical_rect);
}

void LayerSurface::present_if_needed() {
    if (!configured_ || closed_ || frame_pending_ || !shm_.has_damage() || !app_ || !surface_ ||
        width_ <= 0 || height_ <= 0) {
        return;
    }
    static struct wl_callback_listener fl;
    fl.done = &LayerSurface::cb_frame_done;
    if (shm_.commit(app_->compositor_, app_->shm_, app_->viewporter_, surface_, &viewport_, width_,
                    height_, scale_120_, transparent_, on_paint, &frame_cb_, &fl, this)) {
        frame_pending_ = (frame_cb_ != nullptr);
        frames_committed_++;
    }
}

void LayerSurface::handle_configure(uint32_t serial, uint32_t w, uint32_t h) {
    if (layer_surface_) {
        zwlr_layer_surface_v1_ack_configure(layer_surface_, serial);
    }
    int32_t nw = w > 0 ? static_cast<int32_t>(w) : width_;
    int32_t nh = h > 0 ? static_cast<int32_t>(h) : height_;
    bool changed = (!configured_ || nw != width_ || nh != height_);
    width_ = nw;
    height_ = nh;
    configured_ = true;
    if (changed) {
        shm_.invalidate_all();
        if (on_resize && width_ > 0 && height_ > 0) {
            ResizeEvent ev{width_, height_, scale_120_};
            on_resize(ev);
        }
    }
    present_if_needed();
}

void LayerSurface::handle_closed() {
    closed_ = true;
    if (on_closed) {
        on_closed();
    }
}

void LayerSurface::handle_preferred_scale(uint32_t scale_120) {
    if (scale_120 == 0 || scale_120 == scale_120_) {
        return;
    }
    scale_120_ = scale_120;
    shm_.invalidate_all();
    if (configured_ && on_resize && width_ > 0 && height_ > 0) {
        ResizeEvent ev{width_, height_, scale_120_};
        on_resize(ev);
    }
}

void LayerSurface::handle_frame_done() {
    if (frame_cb_) {
        wl_callback_destroy(frame_cb_);
        frame_cb_ = nullptr;
    }
    frame_pending_ = false;
    if (on_frame) {
        on_frame();
    }
}

/* ---------------- App ---------------- */

App::App()
    : display_(nullptr), registry_(nullptr), compositor_(nullptr), shm_(nullptr), seat_(nullptr),
      pointer_(nullptr), keyboard_(nullptr), wm_base_(nullptr), deco_mgr_(nullptr),
      viewporter_(nullptr), frac_scale_mgr_(nullptr), layer_shell_(nullptr), compositor_ver_(0),
      seat_ver_(0),
      disconnected_(false), xkb_ctx_(nullptr), xkb_keymap_(nullptr), xkb_state_(nullptr),
      modifiers_(MOD_NONE), repeat_rate_(25), repeat_delay_(400), repeat_timer_id_(0),
      repeat_keycode_(0), repeat_serial_(0), pointer_focus_(nullptr), keyboard_focus_(nullptr),
      pointer_x_(0), pointer_y_(0), last_input_serial_(0), last_click_time_(0), last_click_btn_(0),
      last_click_x_(0), last_click_y_(0), click_count_(0), cursor_surface_(nullptr),
      cursor_pool_(nullptr), cursor_buffer_(nullptr), cursor_fd_(-1), cursor_pixels_(nullptr),
      cursor_byte_size_(0), cursor_hot_x_(1), cursor_hot_y_(1) {}

App::~App() {
    disconnect();
}

bool App::connect(const char *socket_name) {
    if (display_) {
        return true;
    }
    disconnected_ = false;
    display_ = wl_display_connect(socket_name);
    if (!display_) {
        return false;
    }
    xkb_ctx_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!xkb_ctx_) {
        disconnect();
        return false;
    }

    registry_ = wl_display_get_registry(display_);
    if (!registry_) {
        disconnect();
        return false;
    }
    static struct wl_registry_listener reg_listener;
    reg_listener.global = &App::on_registry_global;
    reg_listener.global_remove = &App::on_registry_remove;
    wl_registry_add_listener(registry_, &reg_listener, this);

    /* Roundtrips: 1) discover globals & bind seat, 2) receive seat caps & get kbd/ptr,
     * 3) receive initial keymap and repeat_info from wl_keyboard.
     */
    if (wl_display_roundtrip(display_) < 0 || wl_display_roundtrip(display_) < 0) {
        disconnect();
        return false;
    }
    if (keyboard_ && wl_display_roundtrip(display_) < 0) {
        disconnect();
        return false;
    }
    if (!compositor_ || !shm_ || !wm_base_) {
        disconnect();
        return false;
    }

    int wl_fd = wl_display_get_fd(display_);
    loop_.set_external_fd(
        wl_fd, [this](short *out_events) { return on_before_poll(out_events); },
        [this](short revents) { on_after_poll(revents); });
    return true;
}

void App::disconnect() {
    cancel_key_repeat();
    loop_.clear_external_fd();
    destroy_default_cursor();

    while (!layer_surfaces_.empty()) {
        LayerSurface *ls = layer_surfaces_.back();
        layer_surfaces_.pop_back();
        delete ls;
    }
    while (!popups_.empty()) {
        Popup *p = popups_.back();
        popups_.pop_back();
        delete p;
    }
    while (!windows_.empty()) {
        Window *w = windows_.back();
        windows_.pop_back();
        delete w;
    }
    for (size_t i = 0; i < outputs_.size(); i++) {
        if (outputs_[i]) {
            if (outputs_[i]->output) {
                wl_output_destroy(outputs_[i]->output);
            }
            delete outputs_[i];
        }
    }
    outputs_.clear();

    if (pointer_) {
        if (seat_ver_ >= WL_POINTER_RELEASE_SINCE_VERSION) {
            wl_pointer_release(pointer_);
        } else {
            wl_pointer_destroy(pointer_);
        }
        pointer_ = nullptr;
    }
    if (keyboard_) {
        if (seat_ver_ >= WL_KEYBOARD_RELEASE_SINCE_VERSION) {
            wl_keyboard_release(keyboard_);
        } else {
            wl_keyboard_destroy(keyboard_);
        }
        keyboard_ = nullptr;
    }
    if (seat_) {
        if (seat_ver_ >= WL_SEAT_RELEASE_SINCE_VERSION) {
            wl_seat_release(seat_);
        } else {
            wl_seat_destroy(seat_);
        }
        seat_ = nullptr;
    }
    if (layer_shell_) {
        zwlr_layer_shell_v1_destroy(layer_shell_);
        layer_shell_ = nullptr;
    }
    if (frac_scale_mgr_) {
        wp_fractional_scale_manager_v1_destroy(frac_scale_mgr_);
        frac_scale_mgr_ = nullptr;
    }
    if (viewporter_) {
        wp_viewporter_destroy(viewporter_);
        viewporter_ = nullptr;
    }
    if (deco_mgr_) {
        zxdg_decoration_manager_v1_destroy(deco_mgr_);
        deco_mgr_ = nullptr;
    }
    if (wm_base_) {
        xdg_wm_base_destroy(wm_base_);
        wm_base_ = nullptr;
    }
    if (shm_) {
        wl_shm_destroy(shm_);
        shm_ = nullptr;
    }
    if (compositor_) {
        wl_compositor_destroy(compositor_);
        compositor_ = nullptr;
    }
    if (registry_) {
        wl_registry_destroy(registry_);
        registry_ = nullptr;
    }
    if (display_) {
        wl_display_disconnect(display_);
        display_ = nullptr;
    }
    if (xkb_state_) {
        xkb_state_unref(xkb_state_);
        xkb_state_ = nullptr;
    }
    if (xkb_keymap_) {
        xkb_keymap_unref(xkb_keymap_);
        xkb_keymap_ = nullptr;
    }
    if (xkb_ctx_) {
        xkb_context_unref(xkb_ctx_);
        xkb_ctx_ = nullptr;
    }
    pointer_focus_ = nullptr;
    keyboard_focus_ = nullptr;
    modifiers_ = MOD_NONE;
    disconnected_ = false;
}

bool App::roundtrip() {
    if (!display_ || disconnected_) {
        return false;
    }
    present_all();
    if (wl_display_roundtrip(display_) < 0) {
        handle_disconnect();
        return false;
    }
    present_all();
    if (wl_display_flush(display_) < 0 && errno != EAGAIN) {
        handle_disconnect();
        return false;
    }
    return true;
}

int App::run() {
    return loop_.run();
}

int App::step(int timeout_ms) {
    int rc = loop_.step(timeout_ms);
    if (display_ && !disconnected_) {
        present_all();
        if (wl_display_flush(display_) < 0 && errno != EAGAIN) {
            handle_disconnect();
        }
    }
    return rc;
}

void App::quit(int exit_code) {
    loop_.quit(exit_code);
}

Window *App::create_window(const WindowOptions &opts) {
    if (!display_ || disconnected_) {
        return nullptr;
    }
    Window *win = new Window(this, opts);
    if (!win) {
        return nullptr;
    }
    if (!win->create_wayland_objects(opts)) {
        delete win;
        return nullptr;
    }
    if (!windows_.push_back(win)) {
        delete win;
        return nullptr;
    }
    wl_display_flush(display_);
    return win;
}

void App::destroy_window(Window *win) {
    if (!win) {
        return;
    }
    if (pointer_focus_ == win->surface_) {
        pointer_focus_ = nullptr;
    }
    if (keyboard_focus_ == win->surface_) {
        keyboard_focus_ = nullptr;
        cancel_key_repeat();
    }
    for (size_t i = 0; i < windows_.size(); i++) {
        if (windows_[i] == win) {
            windows_.erase(i);
            break;
        }
    }
    delete win;
    if (display_ && !disconnected_) {
        wl_display_flush(display_);
    }
}

Popup *App::create_popup(const PopupOptions &opts) {
    if (!display_ || disconnected_) {
        return nullptr;
    }
    Popup *pop = new Popup(this, opts);
    if (!pop) {
        return nullptr;
    }
    if (!pop->create_wayland_objects(opts)) {
        delete pop;
        return nullptr;
    }
    if (!popups_.push_back(pop)) {
        delete pop;
        return nullptr;
    }
    wl_display_flush(display_);
    return pop;
}

void App::destroy_popup(Popup *popup) {
    if (!popup) {
        return;
    }
    if (pointer_focus_ == popup->surface_) {
        pointer_focus_ = nullptr;
    }
    if (keyboard_focus_ == popup->surface_) {
        keyboard_focus_ = nullptr;
        cancel_key_repeat();
    }
    for (size_t i = 0; i < popups_.size(); i++) {
        if (popups_[i] == popup) {
            popups_.erase(i);
            break;
        }
    }
    delete popup;
    if (display_ && !disconnected_) {
        wl_display_flush(display_);
    }
}

LayerSurface *App::create_layer_surface(const LayerSurfaceOptions &opts) {
    if (!display_ || disconnected_ || !layer_shell_) {
        return nullptr;
    }
    LayerSurface *ls = new LayerSurface(this, opts);
    if (!ls) {
        return nullptr;
    }
    if (!ls->create_wayland_objects(opts)) {
        delete ls;
        return nullptr;
    }
    if (!layer_surfaces_.push_back(ls)) {
        delete ls;
        return nullptr;
    }
    wl_display_flush(display_);
    return ls;
}

void App::destroy_layer_surface(LayerSurface *ls) {
    if (!ls) {
        return;
    }
    if (pointer_focus_ == ls->surface_) {
        pointer_focus_ = nullptr;
    }
    if (keyboard_focus_ == ls->surface_) {
        keyboard_focus_ = nullptr;
        cancel_key_repeat();
    }
    for (size_t i = 0; i < layer_surfaces_.size(); i++) {
        if (layer_surfaces_[i] == ls) {
            layer_surfaces_.erase(i);
            break;
        }
    }
    delete ls;
    if (display_ && !disconnected_) {
        wl_display_flush(display_);
    }
}

struct wl_output *App::wl_output_at(size_t index) const {
    if (index >= outputs_.size() || !outputs_[index]) {
        return nullptr;
    }
    return outputs_[index]->output;
}

void App::flush() {
    if (display_ && !disconnected_) {
        wl_display_flush(display_);
    }
}

App::SurfaceTarget App::find_surface_target(struct wl_surface *surf) const {
    SurfaceTarget t{nullptr, nullptr, nullptr};
    if (!surf) {
        return t;
    }
    for (size_t i = 0; i < popups_.size(); i++) {
        if (popups_[i]->surface_ == surf) {
            t.popup = popups_[i];
            return t;
        }
    }
    for (size_t i = 0; i < layer_surfaces_.size(); i++) {
        if (layer_surfaces_[i]->surface_ == surf) {
            t.layer = layer_surfaces_[i];
            return t;
        }
    }
    for (size_t i = 0; i < windows_.size(); i++) {
        if (windows_[i]->surface_ == surf) {
            t.win = windows_[i];
            return t;
        }
    }
    return t;
}

void App::present_all() {
    if (on_before_present) {
        on_before_present();
    }
    for (size_t i = 0; i < layer_surfaces_.size(); i++) {
        layer_surfaces_[i]->present_if_needed();
    }
    for (size_t i = 0; i < windows_.size(); i++) {
        windows_[i]->present_if_needed();
    }
    for (size_t i = 0; i < popups_.size(); i++) {
        popups_[i]->present_if_needed();
    }
}

bool App::on_before_poll(short *out_events) {
    if (!display_ || disconnected_) {
        return false;
    }
    present_all();
    while (wl_display_prepare_read(display_) != 0) {
        if (wl_display_dispatch_pending(display_) < 0) {
            handle_disconnect();
            return false;
        }
        present_all();
    }
    *out_events = POLLIN;
    if (wl_display_flush(display_) < 0) {
        if (errno == EAGAIN) {
            *out_events = static_cast<short>(POLLIN | POLLOUT);
        } else {
            wl_display_cancel_read(display_);
            handle_disconnect();
            return false;
        }
    }
    return true;
}

void App::on_after_poll(short revents) {
    if (!display_ || disconnected_) {
        return;
    }
    if (revents & POLLIN) {
        if (wl_display_read_events(display_) < 0) {
            handle_disconnect();
            return;
        }
        if (wl_display_dispatch_pending(display_) < 0) {
            handle_disconnect();
            return;
        }
    } else {
        wl_display_cancel_read(display_);
    }
    if (revents & POLLOUT) {
        if (wl_display_flush(display_) < 0 && errno != EAGAIN) {
            handle_disconnect();
            return;
        }
    }
    if (revents & (POLLHUP | POLLERR)) {
        handle_disconnect();
    }
}

void App::handle_disconnect() {
    if (disconnected_) {
        return;
    }
    disconnected_ = true;
    cancel_key_repeat();
    loop_.clear_external_fd();
    if (on_disconnect) {
        on_disconnect();
    } else {
        loop_.quit(0);
    }
}

void App::update_modifier_bits() {
    if (!xkb_state_) {
        modifiers_ = MOD_NONE;
        return;
    }
    uint32_t m = MOD_NONE;
    if (xkb_state_mod_name_is_active(xkb_state_, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0) {
        m |= MOD_SHIFT;
    }
    if (xkb_state_mod_name_is_active(xkb_state_, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0) {
        m |= MOD_CTRL;
    }
    if (xkb_state_mod_name_is_active(xkb_state_, XKB_MOD_NAME_ALT, XKB_STATE_MODS_EFFECTIVE) > 0) {
        m |= MOD_ALT;
    }
    if (xkb_state_mod_name_is_active(xkb_state_, XKB_MOD_NAME_LOGO, XKB_STATE_MODS_EFFECTIVE) > 0) {
        m |= MOD_SUPER;
    }
    if (xkb_state_mod_name_is_active(xkb_state_, XKB_MOD_NAME_CAPS, XKB_STATE_MODS_EFFECTIVE) > 0) {
        m |= MOD_CAPS;
    }
    modifiers_ = m;
}

void App::cancel_key_repeat() {
    if (repeat_timer_id_ != 0) {
        loop_.cancel_timer(repeat_timer_id_);
        repeat_timer_id_ = 0;
    }
    repeat_keycode_ = 0;
}

void App::arm_key_repeat(uint32_t keycode, uint32_t serial) {
    cancel_key_repeat();
    if (repeat_rate_ <= 0 || repeat_delay_ <= 0) {
        return;
    }
    if (xkb_keymap_ && !xkb_keymap_key_repeats(xkb_keymap_, keycode + 8u)) {
        return;
    }
    repeat_keycode_ = keycode;
    repeat_serial_ = serial;
    uint32_t interval_ms = static_cast<uint32_t>(1000 / repeat_rate_);
    if (interval_ms == 0) {
        interval_ms = 1;
    }
    repeat_timer_id_ = loop_.add_timer(static_cast<uint32_t>(repeat_delay_), interval_ms, [this]() {
        if (!keyboard_focus_ || repeat_keycode_ == 0) {
            cancel_key_repeat();
            return;
        }
        emit_key_event(KeyEventKind::Down, repeat_keycode_, true, repeat_serial_,
                       static_cast<uint32_t>(monotonic_ms()));
    });
}

void App::emit_key_event(KeyEventKind kind, uint32_t keycode, bool repeat, uint32_t serial,
                         uint32_t time_ms) {
    SurfaceTarget target = find_surface_target(keyboard_focus_);
    if (!target.win && !target.popup && !target.layer && !on_ext_key) {
        return;
    }
    KeyEvent ev;
    ev.kind = kind;
    ev.keycode = keycode;
    ev.modifiers = modifiers_;
    ev.repeat = repeat;
    ev.serial = serial;
    ev.time_ms = time_ms;

    if (xkb_state_) {
        xkb_keycode_t xkb_code = keycode + 8u;
        ev.keysym = static_cast<uint32_t>(xkb_state_key_get_one_sym(xkb_state_, xkb_code));
        if (kind == KeyEventKind::Down && (modifiers_ & (MOD_CTRL | MOD_ALT | MOD_SUPER)) == 0) {
            char buf[16];
            int n = xkb_state_key_get_utf8(xkb_state_, xkb_code, buf, sizeof(buf));
            if (n > 0 && n < static_cast<int>(sizeof(buf))) {
                uint8_t first = static_cast<uint8_t>(buf[0]);
                /* Suppress non-printable ASCII control bytes (Enter/Tab/Esc/Backspace/DEL). */
                if (first >= 0x20u && first != 0x7fu) {
                    memcpy(ev.utf8, buf, static_cast<size_t>(n));
                    ev.utf8[n] = '\0';
                    ev.utf8_len = static_cast<uint8_t>(n);
                }
            }
        }
    }

    if (target.popup && target.popup->on_key) {
        target.popup->on_key(ev);
    } else if (target.layer && target.layer->on_key) {
        target.layer->on_key(ev);
    } else if (target.win && target.win->on_key) {
        target.win->on_key(ev);
    } else if (keyboard_focus_ && on_ext_key) {
        on_ext_key(keyboard_focus_, ev);
    }
}

/* ---------------- Wayland Global & Input Callbacks ---------------- */

void App::on_registry_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface,
                             uint32_t version) {
    auto *app = static_cast<App *>(data);
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        app->compositor_ver_ = ui::min(version, 4u);
        app->compositor_ = static_cast<struct wl_compositor *>(
            wl_registry_bind(reg, name, &wl_compositor_interface, app->compositor_ver_));
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        app->shm_ = static_cast<struct wl_shm *>(
            wl_registry_bind(reg, name, &wl_shm_interface, 1u));
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        uint32_t v = ui::min(version, 6u);
        app->wm_base_ = static_cast<struct xdg_wm_base *>(
            wl_registry_bind(reg, name, &xdg_wm_base_interface, v));
        static struct xdg_wm_base_listener wm_listener;
        wm_listener.ping = &App::on_wm_base_ping;
        xdg_wm_base_add_listener(app->wm_base_, &wm_listener, app);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        app->deco_mgr_ = static_cast<struct zxdg_decoration_manager_v1 *>(
            wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u));
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        app->viewporter_ = static_cast<struct wp_viewporter *>(
            wl_registry_bind(reg, name, &wp_viewporter_interface, 1u));
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        app->frac_scale_mgr_ = static_cast<struct wp_fractional_scale_manager_v1 *>(
            wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1u));
    } else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0) {
        uint32_t v = ui::min(version, 4u);
        app->layer_shell_ = static_cast<struct zwlr_layer_shell_v1 *>(
            wl_registry_bind(reg, name, &zwlr_layer_shell_v1_interface, v));
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !app->seat_) {
        app->seat_ver_ = ui::min(version, 7u);
        app->seat_ = static_cast<struct wl_seat *>(
            wl_registry_bind(reg, name, &wl_seat_interface, app->seat_ver_));
        static struct wl_seat_listener seat_listener;
        seat_listener.capabilities = &App::on_seat_capabilities;
        seat_listener.name = &App::on_seat_name;
        wl_seat_add_listener(app->seat_, &seat_listener, app);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        uint32_t v = ui::min(version, 4u);
        struct wl_output *out = static_cast<struct wl_output *>(
            wl_registry_bind(reg, name, &wl_output_interface, v));
        if (out) {
            OutputInfo *info = new OutputInfo{name, out, 1};
            if (info && app->outputs_.push_back(info)) {
                wl_output_add_listener(out, output_listener(), &info->scale);
            } else {
                delete info;
                wl_output_destroy(out);
            }
        }
    } else if (app->on_registry_global_ext) {
        app->on_registry_global_ext(reg, name, iface, version);
    }
}

void App::on_registry_remove(void *data, struct wl_registry *, uint32_t name) {
    auto *app = static_cast<App *>(data);
    for (size_t i = 0; i < app->outputs_.size(); i++) {
        if (app->outputs_[i] && app->outputs_[i]->name == name) {
            if (app->outputs_[i]->output) {
                wl_output_destroy(app->outputs_[i]->output);
            }
            delete app->outputs_[i];
            app->outputs_.erase(i);
            break;
        }
    }
    if (app->on_registry_remove_ext) {
        app->on_registry_remove_ext(name);
    }
}

void App::on_wm_base_ping(void *, struct xdg_wm_base *wm_base, uint32_t serial) {
    xdg_wm_base_pong(wm_base, serial);
}

void App::on_seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    auto *app = static_cast<App *>(data);
    bool has_ptr = (caps & WL_SEAT_CAPABILITY_POINTER) != 0;
    bool has_kbd = (caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0;

    if (has_ptr && !app->pointer_) {
        app->pointer_ = wl_seat_get_pointer(seat);
        static struct wl_pointer_listener ptr_listener;
        ptr_listener.enter = &App::on_pointer_enter;
        ptr_listener.leave = &App::on_pointer_leave;
        ptr_listener.motion = &App::on_pointer_motion;
        ptr_listener.button = &App::on_pointer_button;
        ptr_listener.axis = &App::on_pointer_axis;
        ptr_listener.frame = &App::on_pointer_frame;
        ptr_listener.axis_source = &App::on_pointer_axis_source;
        ptr_listener.axis_stop = &App::on_pointer_axis_stop;
        ptr_listener.axis_discrete = &App::on_pointer_axis_discrete;
        wl_pointer_add_listener(app->pointer_, &ptr_listener, app);
    } else if (!has_ptr && app->pointer_) {
        if (app->seat_ver_ >= WL_POINTER_RELEASE_SINCE_VERSION) {
            wl_pointer_release(app->pointer_);
        } else {
            wl_pointer_destroy(app->pointer_);
        }
        app->pointer_ = nullptr;
        app->pointer_focus_ = nullptr;
    }

    if (has_kbd && !app->keyboard_) {
        app->keyboard_ = wl_seat_get_keyboard(seat);
        static struct wl_keyboard_listener kbd_listener;
        kbd_listener.keymap = &App::on_keyboard_keymap;
        kbd_listener.enter = &App::on_keyboard_enter;
        kbd_listener.leave = &App::on_keyboard_leave;
        kbd_listener.key = &App::on_keyboard_key;
        kbd_listener.modifiers = &App::on_keyboard_modifiers;
        kbd_listener.repeat_info = &App::on_keyboard_repeat_info;
        wl_keyboard_add_listener(app->keyboard_, &kbd_listener, app);
    } else if (!has_kbd && app->keyboard_) {
        app->cancel_key_repeat();
        if (app->seat_ver_ >= WL_KEYBOARD_RELEASE_SINCE_VERSION) {
            wl_keyboard_release(app->keyboard_);
        } else {
            wl_keyboard_destroy(app->keyboard_);
        }
        app->keyboard_ = nullptr;
        app->keyboard_focus_ = nullptr;
    }
}

void App::on_seat_name(void *, struct wl_seat *, const char *) {}

bool App::ensure_default_cursor() {
    if (cursor_surface_ && cursor_buffer_) {
        return true;
    }
    if (!compositor_ || !shm_) {
        return false;
    }
    static constexpr int32_t CURSOR_W = 24;
    static constexpr int32_t CURSOR_H = 24;
    size_t stride = static_cast<size_t>(CURSOR_W) * sizeof(uint32_t);
    size_t bytes = stride * static_cast<size_t>(CURSOR_H);

    int fd = create_shm_file(bytes);
    if (fd < 0) {
        return false;
    }
    void *mem = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return false;
    }
    auto *pixels = static_cast<uint32_t *>(mem);
    render_default_arrow_cursor(pixels, CURSOR_W, CURSOR_H);

    struct wl_shm_pool *pool = wl_shm_create_pool(shm_, fd, static_cast<int32_t>(bytes));
    if (!pool) {
        munmap(mem, bytes);
        close(fd);
        return false;
    }
    struct wl_buffer *buffer =
        wl_shm_pool_create_buffer(pool, 0, CURSOR_W, CURSOR_H, static_cast<int32_t>(stride),
                                  WL_SHM_FORMAT_ARGB8888);
    if (!buffer) {
        wl_shm_pool_destroy(pool);
        munmap(mem, bytes);
        close(fd);
        return false;
    }
    struct wl_surface *surf = wl_compositor_create_surface(compositor_);
    if (!surf) {
        wl_buffer_destroy(buffer);
        wl_shm_pool_destroy(pool);
        munmap(mem, bytes);
        close(fd);
        return false;
    }

    cursor_fd_ = fd;
    cursor_pixels_ = pixels;
    cursor_byte_size_ = bytes;
    cursor_pool_ = pool;
    cursor_buffer_ = buffer;
    cursor_surface_ = surf;
    cursor_hot_x_ = 1;
    cursor_hot_y_ = 1;

    wl_surface_attach(cursor_surface_, cursor_buffer_, 0, 0);
    wl_surface_damage(cursor_surface_, 0, 0, CURSOR_W, CURSOR_H);
    wl_surface_commit(cursor_surface_);
    return true;
}

void App::destroy_default_cursor() {
    if (cursor_surface_) {
        wl_surface_destroy(cursor_surface_);
        cursor_surface_ = nullptr;
    }
    if (cursor_buffer_) {
        wl_buffer_destroy(cursor_buffer_);
        cursor_buffer_ = nullptr;
    }
    if (cursor_pool_) {
        wl_shm_pool_destroy(cursor_pool_);
        cursor_pool_ = nullptr;
    }
    if (cursor_pixels_ && cursor_pixels_ != MAP_FAILED && cursor_byte_size_ > 0) {
        munmap(cursor_pixels_, cursor_byte_size_);
    }
    cursor_pixels_ = nullptr;
    cursor_byte_size_ = 0;
    if (cursor_fd_ >= 0) {
        close(cursor_fd_);
        cursor_fd_ = -1;
    }
}

void App::on_pointer_enter(void *data, struct wl_pointer *ptr, uint32_t serial,
                           struct wl_surface *surf, int32_t sx, int32_t sy) {
    auto *app = static_cast<App *>(data);
    app->pointer_focus_ = surf;
    app->pointer_x_ = wl_fixed_to_int(sx);
    app->pointer_y_ = wl_fixed_to_int(sy);
    app->last_input_serial_ = serial;

    if (ptr && app->ensure_default_cursor()) {
        wl_pointer_set_cursor(ptr, serial, app->cursor_surface_, app->cursor_hot_x_,
                              app->cursor_hot_y_);
    }

    PointerEvent ev;
    ev.kind = PointerEventKind::Enter;
    ev.x = app->pointer_x_;
    ev.y = app->pointer_y_;
    ev.modifiers = app->modifiers_;
    ev.serial = serial;

    SurfaceTarget t = app->find_surface_target(surf);
    if (t.popup && t.popup->on_pointer) {
        t.popup->on_pointer(ev);
    } else if (t.layer && t.layer->on_pointer) {
        t.layer->on_pointer(ev);
    } else if (t.win) {
        t.win->handle_pointer(ev);
    } else if (surf && app->on_ext_pointer) {
        app->on_ext_pointer(surf, ev);
    }
}

void App::on_pointer_leave(void *data, struct wl_pointer *, uint32_t serial,
                           struct wl_surface *surf) {
    auto *app = static_cast<App *>(data);
    PointerEvent ev;
    ev.kind = PointerEventKind::Leave;
    ev.x = app->pointer_x_;
    ev.y = app->pointer_y_;
    ev.modifiers = app->modifiers_;
    ev.serial = serial;

    if (app->pointer_focus_ == surf) {
        app->pointer_focus_ = nullptr;
    }
    SurfaceTarget t = app->find_surface_target(surf);
    if (t.popup && t.popup->on_pointer) {
        t.popup->on_pointer(ev);
    } else if (t.layer && t.layer->on_pointer) {
        t.layer->on_pointer(ev);
    } else if (t.win) {
        t.win->handle_pointer(ev);
    } else if (surf && app->on_ext_pointer) {
        app->on_ext_pointer(surf, ev);
    }
}

void App::on_pointer_motion(void *data, struct wl_pointer *, uint32_t time_ms, int32_t sx,
                            int32_t sy) {
    auto *app = static_cast<App *>(data);
    app->pointer_x_ = wl_fixed_to_int(sx);
    app->pointer_y_ = wl_fixed_to_int(sy);

    PointerEvent ev;
    ev.kind = PointerEventKind::Motion;
    ev.x = app->pointer_x_;
    ev.y = app->pointer_y_;
    ev.modifiers = app->modifiers_;
    ev.time_ms = time_ms;

    SurfaceTarget t = app->find_surface_target(app->pointer_focus_);
    if (t.popup && t.popup->on_pointer) {
        t.popup->on_pointer(ev);
    } else if (t.layer && t.layer->on_pointer) {
        t.layer->on_pointer(ev);
    } else if (t.win) {
        t.win->handle_pointer(ev);
    } else if (app->pointer_focus_ && app->on_ext_pointer) {
        app->on_ext_pointer(app->pointer_focus_, ev);
    }
}

void App::on_pointer_button(void *data, struct wl_pointer *, uint32_t serial, uint32_t time_ms,
                            uint32_t button, uint32_t state) {
    auto *app = static_cast<App *>(data);
    app->last_input_serial_ = serial;

    bool pressed = (state == WL_POINTER_BUTTON_STATE_PRESSED);
    uint8_t clicks = 1;
    if (pressed) {
        int32_t dx = app->pointer_x_ - app->last_click_x_;
        int32_t dy = app->pointer_y_ - app->last_click_y_;
        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        if (button == app->last_click_btn_ && (time_ms - app->last_click_time_) <= DOUBLE_CLICK_MS &&
            dx <= DOUBLE_CLICK_DIST && dy <= DOUBLE_CLICK_DIST) {
            app->click_count_ = static_cast<uint8_t>(app->click_count_ < 3 ? app->click_count_ + 1 : 1);
        } else {
            app->click_count_ = 1;
        }
        app->last_click_btn_ = button;
        app->last_click_time_ = time_ms;
        app->last_click_x_ = app->pointer_x_;
        app->last_click_y_ = app->pointer_y_;
        clicks = app->click_count_;
    }

    PointerEvent ev;
    ev.kind = pressed ? PointerEventKind::Down : PointerEventKind::Up;
    ev.x = app->pointer_x_;
    ev.y = app->pointer_y_;
    ev.button = linux_button_to_mouse(button);
    ev.modifiers = app->modifiers_;
    ev.serial = serial;
    ev.time_ms = time_ms;
    ev.click_count = clicks;

    SurfaceTarget t = app->find_surface_target(app->pointer_focus_);
    if (t.popup && t.popup->on_pointer) {
        t.popup->on_pointer(ev);
    } else if (t.layer && t.layer->on_pointer) {
        t.layer->on_pointer(ev);
    } else if (t.win) {
        t.win->handle_pointer(ev);
    } else if (app->pointer_focus_ && app->on_ext_pointer) {
        app->on_ext_pointer(app->pointer_focus_, ev);
    }
}

void App::on_pointer_axis(void *data, struct wl_pointer *, uint32_t time_ms, uint32_t axis,
                          int32_t value) {
    auto *app = static_cast<App *>(data);
    int32_t delta = wl_fixed_to_int(value);
    if (delta == 0 && value != 0) {
        delta = (value > 0) ? 1 : -1;
    }

    WheelEvent ev;
    ev.x = app->pointer_x_;
    ev.y = app->pointer_y_;
    ev.dx = (axis == WL_POINTER_AXIS_HORIZONTAL_SCROLL) ? delta : 0;
    ev.dy = (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) ? delta : 0;
    ev.modifiers = app->modifiers_;
    ev.time_ms = time_ms;

    SurfaceTarget t = app->find_surface_target(app->pointer_focus_);
    if (t.popup && t.popup->on_wheel) {
        t.popup->on_wheel(ev);
    } else if (t.layer && t.layer->on_wheel) {
        t.layer->on_wheel(ev);
    } else if (t.win) {
        t.win->handle_wheel(ev);
    } else if (app->pointer_focus_ && app->on_ext_wheel) {
        app->on_ext_wheel(app->pointer_focus_, ev);
    }
}

void App::on_pointer_frame(void *, struct wl_pointer *) {}
void App::on_pointer_axis_source(void *, struct wl_pointer *, uint32_t) {}
void App::on_pointer_axis_stop(void *, struct wl_pointer *, uint32_t, uint32_t) {}
void App::on_pointer_axis_discrete(void *, struct wl_pointer *, uint32_t, int32_t) {}

void App::on_keyboard_keymap(void *data, struct wl_keyboard *, uint32_t format, int fd,
                             uint32_t size) {
    auto *app = static_cast<App *>(data);
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || size == 0 || !app->xkb_ctx_) {
        if (fd >= 0) {
            close(fd);
        }
        return;
    }
    void *map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        return;
    }
    struct xkb_keymap *km = xkb_keymap_new_from_string(
        app->xkb_ctx_, static_cast<const char *>(map), XKB_KEYMAP_FORMAT_TEXT_V1,
        XKB_KEYMAP_COMPILE_NO_FLAGS);
    munmap(map, size);
    if (!km) {
        return;
    }
    struct xkb_state *st = xkb_state_new(km);
    if (!st) {
        xkb_keymap_unref(km);
        return;
    }
    if (app->xkb_state_) {
        xkb_state_unref(app->xkb_state_);
    }
    if (app->xkb_keymap_) {
        xkb_keymap_unref(app->xkb_keymap_);
    }
    app->xkb_keymap_ = km;
    app->xkb_state_ = st;
    app->update_modifier_bits();
}

void App::on_keyboard_enter(void *data, struct wl_keyboard *, uint32_t serial,
                            struct wl_surface *surf, struct wl_array *) {
    auto *app = static_cast<App *>(data);
    app->keyboard_focus_ = surf;
    app->last_input_serial_ = serial;
    app->cancel_key_repeat();
    SurfaceTarget t = app->find_surface_target(surf);
    if (t.layer && t.layer->on_focus) {
        t.layer->on_focus(true);
    }
}

void App::on_keyboard_leave(void *data, struct wl_keyboard *, uint32_t, struct wl_surface *surf) {
    auto *app = static_cast<App *>(data);
    if (app->keyboard_focus_ == surf) {
        app->keyboard_focus_ = nullptr;
    }
    app->cancel_key_repeat();
    SurfaceTarget t = app->find_surface_target(surf);
    if (t.layer && t.layer->on_focus) {
        t.layer->on_focus(false);
    }
}

void App::on_keyboard_key(void *data, struct wl_keyboard *, uint32_t serial, uint32_t time_ms,
                          uint32_t key, uint32_t state) {
    auto *app = static_cast<App *>(data);
    app->last_input_serial_ = serial;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        app->emit_key_event(KeyEventKind::Down, key, false, serial, time_ms);
        app->arm_key_repeat(key, serial);
    } else if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        if (app->repeat_keycode_ == key) {
            app->cancel_key_repeat();
        }
        app->emit_key_event(KeyEventKind::Up, key, false, serial, time_ms);
    }
}

void App::on_keyboard_modifiers(void *data, struct wl_keyboard *, uint32_t, uint32_t depressed,
                                uint32_t latched, uint32_t locked, uint32_t group) {
    auto *app = static_cast<App *>(data);
    if (app->xkb_state_) {
        xkb_state_update_mask(app->xkb_state_, depressed, latched, locked, 0, 0, group);
    }
    app->update_modifier_bits();
}

void App::on_keyboard_repeat_info(void *data, struct wl_keyboard *, int32_t rate, int32_t delay) {
    auto *app = static_cast<App *>(data);
    app->repeat_rate_ = rate;
    app->repeat_delay_ = delay;
}

} // namespace ui
