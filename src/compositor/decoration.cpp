#include "decoration.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace comp {

namespace {

constexpr gfx::Color TITLE_BG_ACTIVE = gfx::Color::rgb(32, 38, 52);       /* #202634 */
constexpr gfx::Color TITLE_BG_INACTIVE = gfx::Color::rgb(26, 30, 40);     /* #1a1e28 */
constexpr gfx::Color TITLE_SEP_ACTIVE = gfx::Color::rgb(52, 62, 82);      /* #343e52 */
constexpr gfx::Color TITLE_SEP_INACTIVE = gfx::Color::rgb(40, 45, 58);    /* #282d3a */
constexpr gfx::Color BORDER_ACTIVE = gfx::Color::rgb(96, 165, 250);       /* #60a5fa */
constexpr gfx::Color BORDER_INACTIVE = gfx::Color::rgb(60, 68, 86);       /* #3c4456 */
constexpr gfx::Color TITLE_TEXT_ACTIVE = gfx::Color::rgb(241, 245, 249);  /* #f1f5f9 */
constexpr gfx::Color TITLE_TEXT_INACTIVE = gfx::Color::rgb(148, 163, 184);/* #94a3b8 */
constexpr gfx::Color BTN_HOVER_BG = gfx::Color::rgb(54, 63, 84);          /* #363f54 */
constexpr gfx::Color BTN_CLOSE_HOVER_BG = gfx::Color::rgb(196, 43, 28);   /* #c42b1c */
constexpr gfx::Color BTN_ICON_ACTIVE = gfx::Color::rgb(226, 232, 240);    /* #e2e8f0 */
constexpr gfx::Color BTN_ICON_INACTIVE = gfx::Color::rgb(148, 163, 184);  /* #94a3b8 */
constexpr gfx::Color BTN_ICON_WHITE = gfx::Color::rgb(255, 255, 255);

/* XDG_TOPLEVEL_RESIZE_EDGE_* standard bit values from xdg-shell.xml. */
constexpr uint32_t EDGE_TOP = 1u;
constexpr uint32_t EDGE_BOTTOM = 2u;
constexpr uint32_t EDGE_LEFT = 4u;
constexpr uint32_t EDGE_RIGHT = 8u;

inline int32_t scale_px(int32_t v, uint32_t scale_120) {
    int64_t n = static_cast<int64_t>(v) * static_cast<int64_t>(scale_120);
    if (n >= 0) {
        return static_cast<int32_t>((n + 60) / 120);
    }
    return -static_cast<int32_t>((-n + 60) / 120);
}

} // namespace

uint32_t window_hit_to_resize_edges(WindowHit hit) {
    switch (hit) {
    case WindowHit::ResizeTop:
        return EDGE_TOP;
    case WindowHit::ResizeBottom:
        return EDGE_BOTTOM;
    case WindowHit::ResizeLeft:
        return EDGE_LEFT;
    case WindowHit::ResizeRight:
        return EDGE_RIGHT;
    case WindowHit::ResizeTopLeft:
        return EDGE_TOP | EDGE_LEFT;
    case WindowHit::ResizeTopRight:
        return EDGE_TOP | EDGE_RIGHT;
    case WindowHit::ResizeBottomLeft:
        return EDGE_BOTTOM | EDGE_LEFT;
    case WindowHit::ResizeBottomRight:
        return EDGE_BOTTOM | EDGE_RIGHT;
    default:
        return 0u;
    }
}

gfx::Rect ssd_outer_rect(int32_t content_x, int32_t content_y, int32_t content_w,
                         int32_t content_h) {
    if (content_w <= 0 || content_h <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{
        content_x - SSD_BORDER_WIDTH,
        content_y - SSD_TITLEBAR_HEIGHT - SSD_BORDER_WIDTH,
        content_w + SSD_BORDER_WIDTH * 2,
        content_h + SSD_TITLEBAR_HEIGHT + SSD_BORDER_WIDTH * 2,
    };
}

gfx::Rect ssd_titlebar_rect(int32_t content_x, int32_t content_y, int32_t content_w) {
    if (content_w <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{content_x, content_y - SSD_TITLEBAR_HEIGHT, content_w, SSD_TITLEBAR_HEIGHT};
}

WindowHit ssd_hit_test(int32_t px, int32_t py, int32_t content_x, int32_t content_y,
                       int32_t content_w, int32_t content_h, bool maximized) {
    if (content_w <= 0 || content_h <= 0) {
        return WindowHit::None;
    }

    int32_t frame_x0 = content_x - SSD_BORDER_WIDTH;
    int32_t frame_y0 = content_y - SSD_TITLEBAR_HEIGHT - SSD_BORDER_WIDTH;
    int32_t frame_x1 = content_x + content_w + SSD_BORDER_WIDTH;
    int32_t frame_y1 = content_y + content_h + SSD_BORDER_WIDTH;

    /* Expanded hit box for easy edge grabbing when not maximized. */
    int32_t pad = maximized ? 0 : (SSD_RESIZE_MARGIN - SSD_BORDER_WIDTH);
    if (px < frame_x0 - pad || py < frame_y0 - pad || px >= frame_x1 + pad ||
        py >= frame_y1 + pad) {
        return WindowHit::None;
    }

    /* Check resize borders outside the inner content + titlebar area when not maximized. */
    if (!maximized) {
        bool on_left = px < content_x;
        bool on_right = px >= content_x + content_w;
        bool on_top = py < content_y - SSD_TITLEBAR_HEIGHT + 3;
        bool on_bottom = py >= content_y + content_h;

        if (on_left || on_right || on_top || on_bottom) {
            bool near_left = px < frame_x0 + SSD_CORNER_MARGIN;
            bool near_right = px >= frame_x1 - SSD_CORNER_MARGIN;
            bool near_top = py < frame_y0 + SSD_CORNER_MARGIN;
            bool near_bottom = py >= frame_y1 - SSD_CORNER_MARGIN;

            if ((on_top && near_left) || (on_left && near_top)) {
                return WindowHit::ResizeTopLeft;
            }
            if ((on_top && near_right) || (on_right && near_top)) {
                return WindowHit::ResizeTopRight;
            }
            if ((on_bottom && near_left) || (on_left && near_bottom)) {
                return WindowHit::ResizeBottomLeft;
            }
            if ((on_bottom && near_right) || (on_right && near_bottom)) {
                return WindowHit::ResizeBottomRight;
            }
            if (on_top) return WindowHit::ResizeTop;
            if (on_bottom) return WindowHit::ResizeBottom;
            if (on_left) return WindowHit::ResizeLeft;
            if (on_right) return WindowHit::ResizeRight;
        }
    }

    /* Inside titlebar [content_x .. content_x + content_w) x [content_y - H .. content_y). */
    if (px >= content_x && px < content_x + content_w && py >= content_y - SSD_TITLEBAR_HEIGHT &&
        py < content_y) {
        int32_t from_right = (content_x + content_w) - px;
        if (from_right <= SSD_BUTTON_WIDTH && content_w >= SSD_BUTTON_WIDTH) {
            return WindowHit::BtnClose;
        }
        if (from_right <= SSD_BUTTON_WIDTH * 2 && content_w >= SSD_BUTTON_WIDTH * 2) {
            return WindowHit::BtnMaximize;
        }
        if (from_right <= SSD_BUTTON_WIDTH * 3 && content_w >= SSD_BUTTON_WIDTH * 3) {
            return WindowHit::BtnMinimize;
        }
        return WindowHit::Titlebar;
    }

    if (px >= content_x && px < content_x + content_w && py >= content_y &&
        py < content_y + content_h) {
        return WindowHit::Content;
    }

    return WindowHit::None;
}

DecorationRenderer::DecorationRenderer() : next_evict_(0) {
    memset(font_path_, 0, sizeof(font_path_));
    for (size_t i = 0; i < MAX_FONT_CACHE; i++) {
        fonts_[i].px_size = 0;
        fonts_[i].loaded = false;
    }
}

DecorationRenderer::~DecorationRenderer() {
    destroy();
}

void DecorationRenderer::init() {
    destroy();
    const char *candidates[] = {
        gfx::DEFAULT_UI_FONT_SEMIBOLD,
        gfx::DEFAULT_UI_FONT_REGULAR,
        "build/fonts/Inter-SemiBold.ttf",
        "build/fonts/Inter-Regular.ttf",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (fonts_[0].font.load_file(candidates[i], 13)) {
            fonts_[0].px_size = 13;
            fonts_[0].loaded = true;
            snprintf(font_path_, sizeof(font_path_), "%s", candidates[i]);
            return;
        }
    }
}

void DecorationRenderer::destroy() {
    for (size_t i = 0; i < MAX_FONT_CACHE; i++) {
        fonts_[i].font.reset();
        fonts_[i].px_size = 0;
        fonts_[i].loaded = false;
    }
    font_path_[0] = '\0';
    next_evict_ = 0;
}

const gfx::Font *DecorationRenderer::font_for_size(uint32_t px_size) {
    if (font_path_[0] == '\0' || px_size == 0) {
        return nullptr;
    }
    for (size_t i = 0; i < MAX_FONT_CACHE; i++) {
        if (fonts_[i].loaded && fonts_[i].px_size == px_size) {
            return &fonts_[i].font;
        }
    }
    size_t slot = MAX_FONT_CACHE;
    for (size_t i = 0; i < MAX_FONT_CACHE; i++) {
        if (!fonts_[i].loaded) {
            slot = i;
            break;
        }
    }
    if (slot == MAX_FONT_CACHE) {
        slot = next_evict_ % MAX_FONT_CACHE;
        next_evict_++;
    }
    fonts_[slot].font.reset();
    fonts_[slot].loaded = false;
    if (fonts_[slot].font.load_file(font_path_, static_cast<int32_t>(px_size))) {
        fonts_[slot].px_size = px_size;
        fonts_[slot].loaded = true;
        return &fonts_[slot].font;
    }
    return fonts_[0].loaded ? &fonts_[0].font : nullptr;
}

SurfaceTexture DecorationRenderer::render_titlebar(Output &out, SurfaceTexture existing,
                                                   int32_t logical_width, const char *title,
                                                   bool active, bool maximized, DecoButton hovered,
                                                   uint32_t scale_120) {
    if (scale_120 < 120u) {
        scale_120 = 120u;
    }
    int32_t width = scale_px(logical_width, scale_120);
    int32_t h = scale_px(SSD_TITLEBAR_HEIGHT, scale_120);
    if (width <= 0 || h <= 0 || width > MAX_SURFACE_DIM || h > MAX_SURFACE_DIM) {
        return nullptr;
    }
    size_t count = static_cast<size_t>(width) * static_cast<size_t>(h);
    auto *pixels = static_cast<uint32_t *>(malloc(count * sizeof(uint32_t)));
    if (!pixels) {
        return nullptr;
    }

    gfx::Canvas canvas(pixels, width, h);
    gfx::Color bg = active ? TITLE_BG_ACTIVE : TITLE_BG_INACTIVE;
    gfx::Color sep = active ? TITLE_SEP_ACTIVE : TITLE_SEP_INACTIVE;
    gfx::Color text_col = active ? TITLE_TEXT_ACTIVE : TITLE_TEXT_INACTIVE;
    gfx::Color icon_col = active ? BTN_ICON_ACTIVE : BTN_ICON_INACTIVE;

    int32_t sep_h = scale_px(1, scale_120);
    if (sep_h < 1) sep_h = 1;
    int32_t btn_w = scale_px(SSD_BUTTON_WIDTH, scale_120);
    int32_t stroke = scale_px(1, scale_120);
    if (stroke < 1) stroke = 1;
    int32_t half_icon = scale_px(5, scale_120);
    if (half_icon < 3) half_icon = 3;

    canvas.clear(bg);
    /* Crisp bottom hairline separating titlebar from client surface. */
    canvas.fill_rect(gfx::Rect{0, h - sep_h, width, sep_h}, sep);

    /* Right-aligned Minimize / Maximize / Close buttons (Windows 11 style). */
    int32_t buttons_left = width;
    if (width >= btn_w) {
        int32_t bx = width - btn_w;
        buttons_left = bx;
        if (hovered == DecoButton::Close) {
            canvas.fill_rect(gfx::Rect{bx, 0, btn_w, h - sep_h}, BTN_CLOSE_HOVER_BG);
        }
        gfx::Color ccol = (hovered == DecoButton::Close) ? BTN_ICON_WHITE : icon_col;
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
        if (hovered == DecoButton::Maximize) {
            canvas.fill_rect(gfx::Rect{bx, 0, btn_w, h - sep_h}, BTN_HOVER_BG);
        }
        int32_t cx = bx + btn_w / 2;
        int32_t cy = (h - sep_h) / 2;
        if (maximized) {
            int32_t sq = scale_px(8, scale_120);
            int32_t off3 = scale_px(3, scale_120);
            canvas.stroke_rect(gfx::Rect{cx - off3, cy - half_icon, sq, sq}, stroke, icon_col);
            canvas.fill_rect(gfx::Rect{cx - half_icon, cy - off3, sq, sq},
                             hovered == DecoButton::Maximize ? BTN_HOVER_BG : bg);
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
        if (hovered == DecoButton::Minimize) {
            canvas.fill_rect(gfx::Rect{bx, 0, btn_w, h - sep_h}, BTN_HOVER_BG);
        }
        int32_t cx = bx + btn_w / 2;
        int32_t cy = (h - sep_h) / 2;
        canvas.fill_rect(gfx::Rect{cx - half_icon, cy, half_icon * 2, stroke}, icon_col);
    }

    /* Draw left-aligned title text rendered natively at the HiDPI font size. */
    uint32_t font_px = static_cast<uint32_t>(scale_px(13, scale_120));
    const gfx::Font *f = font_for_size(font_px);
    int32_t pad_left = scale_px(12, scale_120);
    int32_t pad_gap = scale_px(18, scale_120);
    if (f && title && title[0] != '\0' && buttons_left > pad_gap + 2) {
        canvas.set_clip(gfx::Rect{pad_left, 0, buttons_left - pad_gap, h - sep_h});
        int32_t ty = (h - sep_h - f->line_height()) / 2;
        if (ty < 2) {
            ty = 2;
        }
        f->draw_text(canvas, pad_left, ty, title, text_col);
        canvas.reset_clip();
    }

    SurfaceTexture tex = out.upload_shm(existing, pixels, width, h,
                                        static_cast<uint32_t>(width) * 4u, BufferFormat::Xrgb8888,
                                        nullptr);
    free(pixels);
    return tex;
}

void DecorationRenderer::draw_border(Output &out, int32_t content_x, int32_t content_y,
                                     int32_t content_w, int32_t content_h, bool active,
                                     const gfx::Rect &clip_rect, int32_t border_px,
                                     int32_t titlebar_h) {
    if (content_w <= 0 || content_h <= 0 || clip_rect.empty() || border_px <= 0) {
        return;
    }
    gfx::Rect outer{
        content_x - border_px,
        content_y - titlebar_h - border_px,
        content_w + border_px * 2,
        content_h + titlebar_h + border_px * 2,
    };
    gfx::Color col = active ? BORDER_ACTIVE : BORDER_INACTIVE;

    gfx::Rect top = gfx::Rect{outer.x, outer.y, outer.w, border_px}.intersect(clip_rect);
    gfx::Rect bottom =
        gfx::Rect{outer.x, static_cast<int32_t>(outer.bottom()) - border_px, outer.w, border_px}
            .intersect(clip_rect);
    gfx::Rect left =
        gfx::Rect{outer.x, outer.y + border_px, border_px, outer.h - 2 * border_px}
            .intersect(clip_rect);
    gfx::Rect right =
        gfx::Rect{static_cast<int32_t>(outer.right()) - border_px, outer.y + border_px, border_px,
                  outer.h - 2 * border_px}
            .intersect(clip_rect);

    if (!top.empty()) out.fill_rect(top, col);
    if (!bottom.empty()) out.fill_rect(bottom, col);
    if (!left.empty()) out.fill_rect(left, col);
    if (!right.empty()) out.fill_rect(right, col);
}

} // namespace comp
