#include "decoration.hpp"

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

DecorationRenderer::DecorationRenderer() : font_loaded_(false) {}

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
        if (font_.load_file(candidates[i], 13)) {
            font_loaded_ = true;
            return;
        }
    }
}

void DecorationRenderer::destroy() {
    font_.reset();
    font_loaded_ = false;
}

SurfaceTexture DecorationRenderer::render_titlebar(Output &out, SurfaceTexture existing,
                                                   int32_t width, const char *title, bool active,
                                                   bool maximized, DecoButton hovered) const {
    if (width <= 0 || width > MAX_SURFACE_DIM) {
        return nullptr;
    }
    const int32_t h = SSD_TITLEBAR_HEIGHT;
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

    canvas.clear(bg);
    /* Crisp bottom hairline separating titlebar from client surface. */
    canvas.fill_rect(gfx::Rect{0, h - 1, width, 1}, sep);

    /* Right-aligned Minimize / Maximize / Close buttons (Windows 11 style). */
    int32_t buttons_left = width;
    if (width >= SSD_BUTTON_WIDTH) {
        int32_t bx = width - SSD_BUTTON_WIDTH;
        buttons_left = bx;
        if (hovered == DecoButton::Close) {
            canvas.fill_rect(gfx::Rect{bx, 0, SSD_BUTTON_WIDTH, h - 1}, BTN_CLOSE_HOVER_BG);
        }
        gfx::Color ccol = (hovered == DecoButton::Close) ? BTN_ICON_WHITE : icon_col;
        int32_t cx = bx + SSD_BUTTON_WIDTH / 2;
        int32_t cy = (h - 1) / 2;
        canvas.draw_line_aa(cx - 5, cy - 5, cx + 5, cy + 5, ccol);
        canvas.draw_line_aa(cx - 5, cy + 5, cx + 5, cy - 5, ccol);
    }

    if (width >= SSD_BUTTON_WIDTH * 2) {
        int32_t bx = width - SSD_BUTTON_WIDTH * 2;
        buttons_left = bx;
        if (hovered == DecoButton::Maximize) {
            canvas.fill_rect(gfx::Rect{bx, 0, SSD_BUTTON_WIDTH, h - 1}, BTN_HOVER_BG);
        }
        int32_t cx = bx + SSD_BUTTON_WIDTH / 2;
        int32_t cy = (h - 1) / 2;
        if (maximized) {
            /* Overlapping restore squares. */
            canvas.stroke_rect(gfx::Rect{cx - 3, cy - 5, 8, 8}, 1, icon_col);
            canvas.fill_rect(gfx::Rect{cx - 5, cy - 3, 8, 8},
                             hovered == DecoButton::Maximize ? BTN_HOVER_BG : bg);
            canvas.stroke_rect(gfx::Rect{cx - 5, cy - 3, 8, 8}, 1, icon_col);
        } else {
            canvas.stroke_rect(gfx::Rect{cx - 5, cy - 5, 10, 10}, 1, icon_col);
        }
    }

    if (width >= SSD_BUTTON_WIDTH * 3) {
        int32_t bx = width - SSD_BUTTON_WIDTH * 3;
        buttons_left = bx;
        if (hovered == DecoButton::Minimize) {
            canvas.fill_rect(gfx::Rect{bx, 0, SSD_BUTTON_WIDTH, h - 1}, BTN_HOVER_BG);
        }
        int32_t cx = bx + SSD_BUTTON_WIDTH / 2;
        int32_t cy = (h - 1) / 2;
        canvas.fill_rect(gfx::Rect{cx - 5, cy, 10, 1}, icon_col);
    }

    /* Draw left-aligned title text clipped away from the window control buttons. */
    if (font_loaded_ && title && title[0] != '\0' && buttons_left > 20) {
        canvas.set_clip(gfx::Rect{12, 0, buttons_left - 18, h - 1});
        int32_t ty = (h - 1 - font_.line_height()) / 2;
        if (ty < 2) {
            ty = 2;
        }
        font_.draw_text(canvas, 12, ty, title, text_col);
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
                                     const gfx::Rect &clip_rect) {
    gfx::Rect outer = ssd_outer_rect(content_x, content_y, content_w, content_h);
    if (outer.empty() || clip_rect.empty()) {
        return;
    }
    gfx::Color col = active ? BORDER_ACTIVE : BORDER_INACTIVE;

    gfx::Rect top = gfx::Rect{outer.x, outer.y, outer.w, SSD_BORDER_WIDTH}.intersect(clip_rect);
    gfx::Rect bottom =
        gfx::Rect{outer.x, static_cast<int32_t>(outer.bottom()) - SSD_BORDER_WIDTH, outer.w,
                  SSD_BORDER_WIDTH}
            .intersect(clip_rect);
    gfx::Rect left =
        gfx::Rect{outer.x, outer.y + SSD_BORDER_WIDTH, SSD_BORDER_WIDTH,
                  outer.h - 2 * SSD_BORDER_WIDTH}
            .intersect(clip_rect);
    gfx::Rect right =
        gfx::Rect{static_cast<int32_t>(outer.right()) - SSD_BORDER_WIDTH,
                  outer.y + SSD_BORDER_WIDTH, SSD_BORDER_WIDTH, outer.h - 2 * SSD_BORDER_WIDTH}
            .intersect(clip_rect);

    if (!top.empty()) out.fill_rect(top, col);
    if (!bottom.empty()) out.fill_rect(bottom, col);
    if (!left.empty()) out.fill_rect(left, col);
    if (!right.empty()) out.fill_rect(right, col);
}

} // namespace comp
