#ifndef WINLINUX_GFX_DEMO_SCENE_HPP
#define WINLINUX_GFX_DEMO_SCENE_HPP

#include "canvas.hpp"
#include "cursor.hpp"
#include "text.hpp"

#include <stdint.h>

namespace gfx {

struct DemoState {
    int32_t screen_w;
    int32_t screen_h;
    uint32_t refresh_hz;
    int32_t mouse_x;
    int32_t mouse_y;
    bool button_down;
    bool hw_cursor;
    char last_key[16];
};

struct DemoFonts {
    Font title;
    Font body;
    Font mono;

    /* Loads Inter SemiBold, Inter Regular, and Cascadia Mono from font_dir. */
    bool load(const char *font_dir = "/usr/share/fonts");
    bool valid() const { return title.valid() && body.valid() && mono.valid(); }
};

/* Computes the clamped window rectangle centered under the pointer's titlebar grab point. */
Rect demo_window_rect(int32_t screen_w, int32_t screen_h, int32_t mouse_x, int32_t mouse_y);

/* Renders one deterministic frame of the WinLinux graphics demo onto canvas. */
void demo_render_frame(Canvas &canvas, const DemoFonts &fonts, const DemoState &state,
                       const Cursor *cursor);

} // namespace gfx

#endif
