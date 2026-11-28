#ifndef WINLINUX_COMPOSITOR_DECORATION_HPP
#define WINLINUX_COMPOSITOR_DECORATION_HPP

#include "canvas.hpp"
#include "output.hpp"
#include "text.hpp"

#include <stdint.h>

namespace comp {

constexpr int32_t SSD_TITLEBAR_HEIGHT = 32;
constexpr int32_t SSD_BORDER_WIDTH = 1;
constexpr int32_t SSD_BUTTON_WIDTH = 42;
constexpr int32_t SSD_RESIZE_MARGIN = 6;
constexpr int32_t SSD_CORNER_MARGIN = 12;

enum class DecorationMode : uint8_t {
    ClientSide = 0,
    ServerSide = 1,
};

enum class DecoButton : uint8_t {
    None = 0,
    Minimize = 1,
    Maximize = 2,
    Close = 3,
};

enum class WindowHit : uint8_t {
    None = 0,
    Content = 1,
    Titlebar = 2,
    BtnMinimize = 3,
    BtnMaximize = 4,
    BtnClose = 5,
    ResizeTop = 6,
    ResizeBottom = 7,
    ResizeLeft = 8,
    ResizeRight = 9,
    ResizeTopLeft = 10,
    ResizeTopRight = 11,
    ResizeBottomLeft = 12,
    ResizeBottomRight = 13,
};

/* Maps a resize WindowHit to XDG_TOPLEVEL_RESIZE_EDGE_* bitmask (0 if not a resize edge). */
uint32_t window_hit_to_resize_edges(WindowHit hit);

/* Returns the visual outer bounding rect of a window including SSD titlebar and 1 px border. */
gfx::Rect ssd_outer_rect(int32_t content_x, int32_t content_y, int32_t content_w,
                         int32_t content_h);

/* Returns the 32 px SSD titlebar rect directly above the client content area. */
gfx::Rect ssd_titlebar_rect(int32_t content_x, int32_t content_y, int32_t content_w);

/* Hit-tests a global logical point (px, py) against an SSD window's chrome and resize borders. */
WindowHit ssd_hit_test(int32_t px, int32_t py, int32_t content_x, int32_t content_y,
                       int32_t content_w, int32_t content_h, bool maximized);

/* Renders Windows 11-inspired SSD titlebars at any HiDPI scale into Output SurfaceTextures. */
class DecorationRenderer {
  public:
    DecorationRenderer();
    ~DecorationRenderer();

    DecorationRenderer(const DecorationRenderer &) = delete;
    DecorationRenderer &operator=(const DecorationRenderer &) = delete;

    /* Loads the UI titlebar font if available (gracefully falls back to glyphless titles). */
    void init();
    void destroy();

    /* Renders and uploads a cached titlebar texture scaled by scale_120/120 (XRGB8888). */
    SurfaceTexture render_titlebar(Output &out, SurfaceTexture existing, int32_t logical_width,
                                   const char *title, bool active, bool maximized,
                                   DecoButton hovered, uint32_t scale_120 = 120u);

    /* Draws the crisp window border around an SSD window in output-physical coordinates. */
    static void draw_border(Output &out, int32_t content_x, int32_t content_y, int32_t content_w,
                            int32_t content_h, bool active, const gfx::Rect &clip_rect,
                            int32_t border_px = SSD_BORDER_WIDTH,
                            int32_t titlebar_h = SSD_TITLEBAR_HEIGHT);

  private:
    static constexpr size_t MAX_FONT_CACHE = 4;

    struct FontSlot {
        uint32_t px_size;
        gfx::Font font;
        bool loaded;
    };

    const gfx::Font *font_for_size(uint32_t px_size);

    char font_path_[128];
    FontSlot fonts_[MAX_FONT_CACHE];
    size_t next_evict_;
};

} // namespace comp

#endif
