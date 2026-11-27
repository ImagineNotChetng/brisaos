#ifndef WINLINUX_GFX_TEXT_HPP
#define WINLINUX_GFX_TEXT_HPP

#include "canvas.hpp"

#include <stddef.h>
#include <stdint.h>

typedef struct FT_LibraryRec_ *FT_Library;
typedef struct FT_FaceRec_ *FT_Face;
typedef struct hb_blob_t hb_blob_t;
typedef struct hb_face_t hb_face_t;
typedef struct hb_font_t hb_font_t;
typedef struct hb_buffer_t hb_buffer_t;

namespace gfx {

constexpr const char *DEFAULT_UI_FONT_REGULAR = "/usr/share/fonts/Inter-Regular.ttf";
constexpr const char *DEFAULT_UI_FONT_SEMIBOLD = "/usr/share/fonts/Inter-SemiBold.ttf";
constexpr const char *DEFAULT_MONO_FONT = "/usr/share/fonts/CascadiaMono.ttf";

enum class TextAlign : uint8_t {
    Left = 0,
    Center = 1,
    Right = 2,
};

struct TextMetrics {
    int32_t width;
    int32_t height;
    int32_t line_count;
};

struct TextOptions {
    int32_t max_width = 0;   /* <= 0 disables word wrapping (only explicit '\n' breaks lines) */
    int32_t line_height = 0; /* <= 0 uses the font's natural line_height() */
    TextAlign align = TextAlign::Left;
    bool kerning = true;     /* Enable/disable OpenType GPOS 'kern' feature */
};

/* Decodes one UTF-8 codepoint from s[0..len). Returns bytes consumed (>= 1 on non-empty input).
 * Invalid sequences consume 1 byte and output U+FFFD (0xFFFD).
 */
size_t utf8_decode(const char *s, size_t len, uint32_t *out_cp);

class Font {
  public:
    Font();
    ~Font();

    Font(const Font &) = delete;
    Font &operator=(const Font &) = delete;
    Font(Font &&other) noexcept;
    Font &operator=(Font &&other) noexcept;

    /* Loads a TrueType/OpenType font file at the given pixel size. */
    bool load_file(const char *path, uint32_t pixel_size);

    /* Loads a TrueType/OpenType font from a memory buffer (copied internally). */
    bool load_memory(const uint8_t *data, size_t size, uint32_t pixel_size);

    /* Changes the active pixel size and invalidates cached glyph bitmaps. */
    bool set_pixel_size(uint32_t pixel_size);

    /* Releases all font and glyph cache resources. */
    void reset();

    bool valid() const { return ft_face_ != nullptr && hb_font_ != nullptr; }
    uint32_t pixel_size() const { return pixel_size_; }
    int32_t ascent() const { return ascent_; }
    int32_t descent() const { return descent_; }
    int32_t line_height() const { return line_height_; }

    /* Measures single- or multi-line UTF-8 text using the given layout options. */
    TextMetrics measure_text(const char *utf8, size_t len, const TextOptions &opts = {}) const;
    TextMetrics measure_text(const char *utf8, const TextOptions &opts = {}) const;

    /* Draws UTF-8 text into canvas at top-left (x, y), clipped to canvas.clip(). */
    TextMetrics draw_text(Canvas &canvas, int32_t x, int32_t y, const char *utf8, size_t len,
                          Color color, const TextOptions &opts = {}) const;
    TextMetrics draw_text(Canvas &canvas, int32_t x, int32_t y, const char *utf8, Color color,
                          const TextOptions &opts = {}) const;

  private:
    static constexpr size_t CACHE_SIZE = 256;

    struct CachedGlyph {
        uint32_t glyph_id;
        bool occupied;
        int32_t left;
        int32_t top;
        uint32_t width;
        uint32_t height;
        uint8_t *bitmap;
    };

    void clear_cache() const;
    const CachedGlyph *rasterize_glyph(uint32_t glyph_id) const;
    int32_t shape_line(const char *text, size_t len, bool kerning) const;
    void draw_shaped_line(Canvas &canvas, int32_t x, int32_t baseline_y, Color color) const;
    TextMetrics layout_text(Canvas *canvas, int32_t x, int32_t y, const char *utf8, size_t len,
                            Color color, const TextOptions &opts) const;

    FT_Library ft_lib_;
    FT_Face ft_face_;
    hb_blob_t *hb_blob_;
    hb_face_t *hb_face_;
    hb_font_t *hb_font_;
    mutable hb_buffer_t *hb_buf_;
    uint8_t *font_data_;
    size_t font_data_size_;
    uint32_t pixel_size_;
    int32_t ascent_;
    int32_t descent_;
    int32_t line_height_;
    mutable CachedGlyph cache_[CACHE_SIZE];
};

} // namespace gfx

#endif
