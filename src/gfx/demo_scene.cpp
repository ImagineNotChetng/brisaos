#include "demo_scene.hpp"

#include <stdio.h>
#include <string.h>

namespace gfx {

namespace {

constexpr int32_t TASKBAR_HEIGHT = 36;
constexpr int32_t TASKBAR_MIN_SCREEN_H = 240;
constexpr int32_t WIN_DEFAULT_W = 360;
constexpr int32_t WIN_DEFAULT_H = 192;
constexpr int32_t WIN_TITLEBAR_H = 36;
constexpr int32_t WIN_MARGIN = 12;
constexpr int32_t WIN_RADIUS = 10;

int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (hi < lo) {
        return lo;
    }
    return v < lo ? lo : (v > hi ? hi : v);
}

bool load_font_from_dir(Font &font, const char *dir, const char *filename, uint32_t px_size) {
    char path[256];
    int n = snprintf(path, sizeof(path), "%s/%s", dir, filename);
    if (n < 0 || static_cast<size_t>(n) >= sizeof(path)) {
        return false;
    }
    return font.load_file(path, px_size);
}

void draw_caption_controls(Canvas &canvas, const Rect &win) {
    const Color icon_col = Color::rgb(190, 200, 214);
    int32_t cy = win.y + WIN_TITLEBAR_H / 2;

    /* Minimize dash */
    int32_t min_x = win.x + win.w - 86;
    canvas.fill_rect(Rect{min_x, cy, 10, 1}, icon_col);

    /* Maximize square */
    int32_t max_x = win.x + win.w - 58;
    canvas.stroke_rect(Rect{max_x, cy - 5, 10, 10}, 1, icon_col);

    /* Close X */
    int32_t cls_x = win.x + win.w - 30;
    canvas.draw_line_aa(cls_x, cy - 4, cls_x + 8, cy + 4, icon_col);
    canvas.draw_line_aa(cls_x + 8, cy - 4, cls_x, cy + 4, icon_col);
}

void draw_taskbar(Canvas &canvas, const DemoFonts &fonts, const DemoState &state) {
    int32_t w = canvas.width();
    int32_t h = canvas.height();
    if (h < TASKBAR_MIN_SCREEN_H) {
        return;
    }
    int32_t bar_y = h - TASKBAR_HEIGHT;
    canvas.fill_rect(Rect{0, bar_y, w, TASKBAR_HEIGHT}, Color::rgb(24, 32, 46));
    canvas.fill_rect(Rect{0, bar_y, w, 1}, Color::rgba(255, 255, 255, 28));

    /* Left WinLinux badge */
    canvas.fill_rounded_rect(Rect{14, bar_y + 11, 14, 14}, 3, Color::rgb(0, 120, 212));
    fonts.title.draw_text(canvas, 36, bar_y + 9, "WinLinux", Color::rgb(235, 240, 248));

    /* Right display mode + cursor mode status */
    char right_buf[64];
    snprintf(right_buf, sizeof(right_buf), "%dx%d @ %u Hz  [%s]", state.screen_w, state.screen_h,
             state.refresh_hz, state.hw_cursor ? "HW cursor" : "SW cursor");
    TextOptions right_opts{};
    right_opts.max_width = w > 220 ? (w - 180) : w;
    right_opts.align = TextAlign::Right;
    fonts.mono.draw_text(canvas, w - right_opts.max_width - 14, bar_y + 11, right_buf,
                         Color::rgb(172, 186, 206), right_opts);
}

} // namespace

bool DemoFonts::load(const char *font_dir) {
    const char *dir = (font_dir && font_dir[0] != '\0') ? font_dir : "/usr/share/fonts";
    title.reset();
    body.reset();
    mono.reset();
    if (!load_font_from_dir(title, dir, "Inter-SemiBold.ttf", 15)) {
        return false;
    }
    if (!load_font_from_dir(body, dir, "Inter-Regular.ttf", 13)) {
        title.reset();
        return false;
    }
    if (!load_font_from_dir(mono, dir, "CascadiaMono.ttf", 12)) {
        title.reset();
        body.reset();
        return false;
    }
    return true;
}

Rect demo_window_rect(int32_t screen_w, int32_t screen_h, int32_t mouse_x, int32_t mouse_y) {
    int32_t sw = screen_w > 0 ? screen_w : 1;
    int32_t sh = screen_h > 0 ? screen_h : 1;
    int32_t usable_h = (sh >= TASKBAR_MIN_SCREEN_H) ? (sh - TASKBAR_HEIGHT) : sh;

    int32_t win_w = WIN_DEFAULT_W;
    int32_t win_h = WIN_DEFAULT_H;
    if (win_w > sw - 2 * WIN_MARGIN) {
        win_w = sw > 2 * WIN_MARGIN ? (sw - 2 * WIN_MARGIN) : sw;
    }
    if (win_h > usable_h - 2 * WIN_MARGIN) {
        win_h = usable_h > 2 * WIN_MARGIN ? (usable_h - 2 * WIN_MARGIN) : usable_h;
    }

    int32_t margin_x = (sw >= win_w + 2 * WIN_MARGIN) ? WIN_MARGIN : 0;
    int32_t margin_y = (usable_h >= win_h + 2 * WIN_MARGIN) ? WIN_MARGIN : 0;

    int32_t wx = clamp_i32(mouse_x - win_w / 2, margin_x, sw - win_w - margin_x);
    int32_t wy = clamp_i32(mouse_y - WIN_TITLEBAR_H / 2, margin_y, usable_h - win_h - margin_y);
    return Rect{wx, wy, win_w, win_h};
}

void demo_render_frame(Canvas &canvas, const DemoFonts &fonts, const DemoState &state,
                       const Cursor *cursor) {
    canvas.reset_clip();

    /* Clean dark-slate Fluent backdrop. */
    canvas.clear(Color::rgb(18, 28, 46));
    draw_taskbar(canvas, fonts, state);

    Rect win = demo_window_rect(state.screen_w, state.screen_h, state.mouse_x, state.mouse_y);

    /* Layered soft drop shadow behind the floating window card. */
    canvas.fill_rounded_rect(Rect{win.x + 2, win.y + 7, win.w, win.h}, WIN_RADIUS,
                             Color::rgba(0, 0, 0, 56));
    canvas.fill_rounded_rect(Rect{win.x + 1, win.y + 3, win.w, win.h}, WIN_RADIUS,
                             Color::rgba(0, 0, 0, 40));

    /* Window surface. */
    canvas.fill_rounded_rect(win, WIN_RADIUS, Color::rgb(32, 37, 48));

    /* Rounded titlebar fill clipped to top band so top corners stay anti-aliased. */
    canvas.set_clip(Rect{win.x, win.y, win.w, WIN_TITLEBAR_H});
    canvas.fill_rounded_rect(win, WIN_RADIUS, Color::rgb(41, 47, 61));
    canvas.reset_clip();

    canvas.fill_rect(Rect{win.x + 1, win.y + WIN_TITLEBAR_H, win.w - 2, 1},
                     Color::rgba(255, 255, 255, 24));

    /* Titlebar accent icon, title text, and window control glyphs. */
    Color accent = state.button_down ? Color::rgb(76, 194, 255) : Color::rgb(0, 120, 212);
    canvas.fill_rounded_rect(Rect{win.x + 14, win.y + 11, 14, 14}, 4, accent);
    canvas.set_clip(Rect{win.x + 34, win.y, win.w - 126, WIN_TITLEBAR_H});
    fonts.title.draw_text(canvas, win.x + 36, win.y + 9, "WinLinux Window",
                          Color::rgb(242, 246, 252));
    canvas.reset_clip();
    draw_caption_controls(canvas, win);

    /* Window content clipped inside the body area. */
    canvas.set_clip(Rect{win.x + 1, win.y + WIN_TITLEBAR_H + 1, win.w - 2,
                         win.h - WIN_TITLEBAR_H - 2});

    TextOptions body_opts{};
    body_opts.max_width = win.w - 32;
    fonts.body.draw_text(canvas, win.x + 16, win.y + 48,
                         "Window follows the mouse pointer at the\ndisplay refresh rate via DRM/KMS.",
                         Color::rgb(212, 221, 235), body_opts);

    /* Telemetry panel showing exact pointer and window coordinates. */
    Rect panel{win.x + 16, win.y + 94, win.w - 32, 54};
    canvas.fill_rounded_rect(panel, 6, Color::rgb(22, 26, 35));
    canvas.stroke_rounded_rect(panel, 6, 1, Color::rgba(255, 255, 255, 22));

    char line1[64];
    snprintf(line1, sizeof(line1), "Pointer: (%d, %d)%s", state.mouse_x, state.mouse_y,
             state.button_down ? "  [CLICK]" : "");
    char line2[64];
    snprintf(line2, sizeof(line2), "Window:  (%d, %d)  %u Hz", win.x, win.y, state.refresh_hz);

    fonts.mono.draw_text(canvas, panel.x + 12, panel.y + 10, line1,
                         state.button_down ? Color::rgb(112, 212, 255) : Color::rgb(112, 222, 180));
    fonts.mono.draw_text(canvas, panel.x + 12, panel.y + 30, line2, Color::rgb(190, 204, 224));

    char footer[80];
    if (state.last_key[0] != '\0') {
        snprintf(footer, sizeof(footer), "Key: %s  |  Esc or Q to exit", state.last_key);
    } else {
        snprintf(footer, sizeof(footer), "Move mouse or click  |  Esc or Q to exit");
    }
    fonts.body.draw_text(canvas, win.x + 16, win.y + 160, footer, Color::rgb(144, 158, 178));

    canvas.reset_clip();

    /* Window outline: highlights in Fluent accent blue while left button is held. */
    Color border_col = state.button_down ? Color::rgb(76, 194, 255)
                                         : Color::rgba(255, 255, 255, 48);
    canvas.stroke_rounded_rect(win, WIN_RADIUS, state.button_down ? 2 : 1, border_col);

    if (cursor) {
        cursor->draw_software(canvas);
    }
}

} // namespace gfx
