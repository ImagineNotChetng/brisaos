#include "text.hpp"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ot.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace gfx {

namespace {

constexpr uint32_t MAX_FONT_FILE_BYTES = 32u * 1024u * 1024u;
constexpr uint32_t UTF8_REPLACEMENT = 0xfffdu;

struct LineSlice {
    size_t offset;
    size_t length;
    int32_t width;
};

struct LineList {
    LineSlice *items;
    size_t count;
    size_t cap;

    LineList() : items(nullptr), count(0), cap(0) {}
    ~LineList() { free(items); }

    bool push(size_t off, size_t len, int32_t w) {
        if (count == cap) {
            size_t next_cap = cap ? cap * 2 : 16;
            LineSlice *next = static_cast<LineSlice *>(realloc(items, next_cap * sizeof(LineSlice)));
            if (!next) {
                return false;
            }
            items = next;
            cap = next_cap;
        }
        items[count++] = LineSlice{off, len, w};
        return true;
    }
};

constexpr int32_t round_26_6(int32_t v) {
    return (v >= 0) ? ((v + 32) >> 6) : -(((-v) + 32) >> 6);
}

bool is_space_cp(uint32_t cp) {
    return cp == ' ' || cp == '\t';
}

/* Trims trailing ASCII spaces/tabs from a wrapped line slice. */
size_t trim_trailing_spaces(const char *s, size_t len) {
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t')) {
        len--;
    }
    return len;
}

} // namespace

size_t utf8_decode(const char *s, size_t len, uint32_t *out_cp) {
    if (!s || len == 0) {
        if (out_cp) {
            *out_cp = 0;
        }
        return 0;
    }

    uint8_t b0 = static_cast<uint8_t>(s[0]);
    uint32_t cp = UTF8_REPLACEMENT;
    size_t consumed = 1;

    if (b0 < 0x80u) {
        cp = b0;
        consumed = 1;
    } else if ((b0 & 0xe0u) == 0xc0u && len >= 2) {
        uint8_t b1 = static_cast<uint8_t>(s[1]);
        if ((b1 & 0xc0u) == 0x80u) {
            uint32_t v = ((static_cast<uint32_t>(b0) & 0x1fu) << 6) | (b1 & 0x3fu);
            if (v >= 0x80u) {
                cp = v;
                consumed = 2;
            }
        }
    } else if ((b0 & 0xf0u) == 0xe0u && len >= 3) {
        uint8_t b1 = static_cast<uint8_t>(s[1]);
        uint8_t b2 = static_cast<uint8_t>(s[2]);
        if ((b1 & 0xc0u) == 0x80u && (b2 & 0xc0u) == 0x80u) {
            uint32_t v = ((static_cast<uint32_t>(b0) & 0x0fu) << 12) |
                         ((static_cast<uint32_t>(b1) & 0x3fu) << 6) | (b2 & 0x3fu);
            if (v >= 0x800u && !(v >= 0xd800u && v <= 0xdfffu)) {
                cp = v;
                consumed = 3;
            }
        }
    } else if ((b0 & 0xf8u) == 0xf0u && len >= 4) {
        uint8_t b1 = static_cast<uint8_t>(s[1]);
        uint8_t b2 = static_cast<uint8_t>(s[2]);
        uint8_t b3 = static_cast<uint8_t>(s[3]);
        if ((b1 & 0xc0u) == 0x80u && (b2 & 0xc0u) == 0x80u && (b3 & 0xc0u) == 0x80u) {
            uint32_t v = ((static_cast<uint32_t>(b0) & 0x07u) << 18) |
                         ((static_cast<uint32_t>(b1) & 0x3fu) << 12) |
                         ((static_cast<uint32_t>(b2) & 0x3fu) << 6) | (b3 & 0x3fu);
            if (v >= 0x10000u && v <= 0x10ffffu) {
                cp = v;
                consumed = 4;
            }
        }
    }

    if (out_cp) {
        *out_cp = cp;
    }
    return consumed;
}

Font::Font()
    : ft_lib_(nullptr), ft_face_(nullptr), hb_blob_(nullptr), hb_face_(nullptr),
      hb_font_(nullptr), hb_buf_(nullptr), font_data_(nullptr), font_data_size_(0),
      pixel_size_(0), ascent_(0), descent_(0), line_height_(0) {
    memset(cache_, 0, sizeof(cache_));
}

Font::~Font() {
    reset();
}

Font::Font(Font &&other) noexcept
    : ft_lib_(other.ft_lib_), ft_face_(other.ft_face_), hb_blob_(other.hb_blob_),
      hb_face_(other.hb_face_), hb_font_(other.hb_font_), hb_buf_(other.hb_buf_),
      font_data_(other.font_data_), font_data_size_(other.font_data_size_),
      pixel_size_(other.pixel_size_), ascent_(other.ascent_), descent_(other.descent_),
      line_height_(other.line_height_) {
    memcpy(cache_, other.cache_, sizeof(cache_));
    other.ft_lib_ = nullptr;
    other.ft_face_ = nullptr;
    other.hb_blob_ = nullptr;
    other.hb_face_ = nullptr;
    other.hb_font_ = nullptr;
    other.hb_buf_ = nullptr;
    other.font_data_ = nullptr;
    other.font_data_size_ = 0;
    other.pixel_size_ = 0;
    other.ascent_ = 0;
    other.descent_ = 0;
    other.line_height_ = 0;
    memset(other.cache_, 0, sizeof(other.cache_));
}

Font &Font::operator=(Font &&other) noexcept {
    if (this != &other) {
        reset();
        ft_lib_ = other.ft_lib_;
        ft_face_ = other.ft_face_;
        hb_blob_ = other.hb_blob_;
        hb_face_ = other.hb_face_;
        hb_font_ = other.hb_font_;
        hb_buf_ = other.hb_buf_;
        font_data_ = other.font_data_;
        font_data_size_ = other.font_data_size_;
        pixel_size_ = other.pixel_size_;
        ascent_ = other.ascent_;
        descent_ = other.descent_;
        line_height_ = other.line_height_;
        memcpy(cache_, other.cache_, sizeof(cache_));
        other.ft_lib_ = nullptr;
        other.ft_face_ = nullptr;
        other.hb_blob_ = nullptr;
        other.hb_face_ = nullptr;
        other.hb_font_ = nullptr;
        other.hb_buf_ = nullptr;
        other.font_data_ = nullptr;
        other.font_data_size_ = 0;
        other.pixel_size_ = 0;
        other.ascent_ = 0;
        other.descent_ = 0;
        other.line_height_ = 0;
        memset(other.cache_, 0, sizeof(other.cache_));
    }
    return *this;
}

void Font::clear_cache() const {
    for (size_t i = 0; i < CACHE_SIZE; i++) {
        free(cache_[i].bitmap);
        cache_[i].bitmap = nullptr;
        cache_[i].occupied = false;
        cache_[i].glyph_id = 0;
    }
}

void Font::reset() {
    clear_cache();
    if (hb_buf_) {
        hb_buffer_destroy(hb_buf_);
        hb_buf_ = nullptr;
    }
    if (hb_font_) {
        hb_font_destroy(hb_font_);
        hb_font_ = nullptr;
    }
    if (hb_face_) {
        hb_face_destroy(hb_face_);
        hb_face_ = nullptr;
    }
    if (hb_blob_) {
        hb_blob_destroy(hb_blob_);
        hb_blob_ = nullptr;
    }
    if (ft_face_) {
        FT_Done_Face(ft_face_);
        ft_face_ = nullptr;
    }
    if (ft_lib_) {
        FT_Done_FreeType(ft_lib_);
        ft_lib_ = nullptr;
    }
    free(font_data_);
    font_data_ = nullptr;
    font_data_size_ = 0;
    pixel_size_ = 0;
    ascent_ = 0;
    descent_ = 0;
    line_height_ = 0;
}

bool Font::load_file(const char *path, uint32_t pixel_size) {
    if (!path || pixel_size == 0) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return false;
    }
    long sz = ftell(f);
    if (sz <= 0 || static_cast<unsigned long>(sz) > MAX_FONT_FILE_BYTES) {
        fclose(f);
        return false;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return false;
    }
    uint8_t *buf = static_cast<uint8_t *>(malloc(static_cast<size_t>(sz)));
    if (!buf) {
        fclose(f);
        return false;
    }
    size_t nread = fread(buf, 1, static_cast<size_t>(sz), f);
    fclose(f);
    if (nread != static_cast<size_t>(sz)) {
        free(buf);
        return false;
    }
    bool ok = load_memory(buf, nread, pixel_size);
    free(buf);
    return ok;
}

bool Font::load_memory(const uint8_t *data, size_t size, uint32_t pixel_size) {
    reset();
    if (!data || size == 0 || size > MAX_FONT_FILE_BYTES || pixel_size == 0) {
        return false;
    }

    font_data_ = static_cast<uint8_t *>(malloc(size));
    if (!font_data_) {
        return false;
    }
    memcpy(font_data_, data, size);
    font_data_size_ = size;

    if (FT_Init_FreeType(&ft_lib_) != 0) {
        reset();
        return false;
    }
    if (FT_New_Memory_Face(ft_lib_, font_data_, static_cast<FT_Long>(font_data_size_), 0,
                           &ft_face_) != 0) {
        reset();
        return false;
    }

    hb_blob_ = hb_blob_create(reinterpret_cast<const char *>(font_data_),
                              static_cast<unsigned int>(font_data_size_), HB_MEMORY_MODE_READONLY,
                              nullptr, nullptr);
    if (!hb_blob_) {
        reset();
        return false;
    }
    hb_face_ = hb_face_create(hb_blob_, 0);
    if (!hb_face_) {
        reset();
        return false;
    }
    hb_font_ = hb_font_create(hb_face_);
    if (!hb_font_) {
        reset();
        return false;
    }
    hb_ot_font_set_funcs(hb_font_);

    hb_buf_ = hb_buffer_create();
    if (!hb_buf_) {
        reset();
        return false;
    }

    if (!set_pixel_size(pixel_size)) {
        reset();
        return false;
    }
    return true;
}

bool Font::set_pixel_size(uint32_t pixel_size) {
    if (!valid() || pixel_size == 0 || pixel_size > 2048u) {
        return false;
    }
    if (FT_Set_Pixel_Sizes(ft_face_, 0, pixel_size) != 0) {
        return false;
    }
    int scale = static_cast<int>(pixel_size) * 64;
    hb_font_set_scale(hb_font_, scale, scale);
    hb_font_set_ppem(hb_font_, pixel_size, pixel_size);

    clear_cache();
    pixel_size_ = pixel_size;

    const FT_Size_Metrics &m = ft_face_->size->metrics;
    ascent_ = round_26_6(static_cast<int32_t>(m.ascender));
    descent_ = round_26_6(static_cast<int32_t>(-m.descender));
    line_height_ = round_26_6(static_cast<int32_t>(m.height));
    if (ascent_ <= 0) {
        ascent_ = static_cast<int32_t>(pixel_size);
    }
    if (descent_ < 0) {
        descent_ = 0;
    }
    if (line_height_ < ascent_ + descent_) {
        line_height_ = ascent_ + descent_;
    }
    return true;
}

const Font::CachedGlyph *Font::rasterize_glyph(uint32_t glyph_id) const {
    if (!valid()) {
        return nullptr;
    }
    size_t slot = static_cast<size_t>(glyph_id) % CACHE_SIZE;
    CachedGlyph &entry = cache_[slot];
    if (entry.occupied && entry.glyph_id == glyph_id) {
        return &entry;
    }

    if (FT_Load_Glyph(ft_face_, glyph_id, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP) != 0) {
        return nullptr;
    }
    if (FT_Render_Glyph(ft_face_->glyph, FT_RENDER_MODE_NORMAL) != 0) {
        return nullptr;
    }

    const FT_GlyphSlot gs = ft_face_->glyph;
    const FT_Bitmap &bm = gs->bitmap;

    free(entry.bitmap);
    entry.bitmap = nullptr;
    entry.occupied = true;
    entry.glyph_id = glyph_id;
    entry.left = gs->bitmap_left;
    entry.top = gs->bitmap_top;
    entry.width = bm.width;
    entry.height = bm.rows;

    if (bm.width > 0 && bm.rows > 0 && bm.buffer) {
        size_t total = static_cast<size_t>(bm.width) * static_cast<size_t>(bm.rows);
        entry.bitmap = static_cast<uint8_t *>(malloc(total));
        if (!entry.bitmap) {
            entry.occupied = false;
            return nullptr;
        }
        int pitch = bm.pitch;
        for (uint32_t row = 0; row < bm.rows; row++) {
            const uint8_t *src =
                (pitch >= 0) ? (bm.buffer + static_cast<size_t>(row) * static_cast<size_t>(pitch))
                             : (bm.buffer + static_cast<size_t>(bm.rows - 1u - row) *
                                                static_cast<size_t>(-pitch));
            memcpy(entry.bitmap + static_cast<size_t>(row) * bm.width, src, bm.width);
        }
    }
    return &entry;
}

int32_t Font::shape_line(const char *text, size_t len, bool kerning) const {
    hb_buffer_reset(hb_buf_);
    if (!text || len == 0) {
        return 0;
    }
    hb_buffer_add_utf8(hb_buf_, text, static_cast<int>(len), 0, static_cast<int>(len));
    hb_buffer_guess_segment_properties(hb_buf_);

    hb_feature_t features[1];
    unsigned int num_features = 0;
    if (!kerning) {
        features[0].tag = HB_TAG('k', 'e', 'r', 'n');
        features[0].value = 0;
        features[0].start = 0;
        features[0].end = static_cast<unsigned int>(-1);
        num_features = 1;
    }
    hb_shape(hb_font_, hb_buf_, features, num_features);

    unsigned int count = 0;
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(hb_buf_, &count);
    int64_t total_x = 0;
    for (unsigned int i = 0; i < count; i++) {
        total_x += pos[i].x_advance;
    }
    return round_26_6(static_cast<int32_t>(total_x));
}

void Font::draw_shaped_line(Canvas &canvas, int32_t x, int32_t baseline_y, Color color) const {
    if (color.a == 0 || canvas.clip().empty()) {
        return;
    }
    unsigned int count = 0;
    const hb_glyph_info_t *info = hb_buffer_get_glyph_infos(hb_buf_, &count);
    const hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(hb_buf_, &count);

    int64_t pen_x = static_cast<int64_t>(x) * 64;
    int64_t pen_y = static_cast<int64_t>(baseline_y) * 64;

    for (unsigned int i = 0; i < count; i++) {
        const CachedGlyph *g = rasterize_glyph(info[i].codepoint);
        if (g && g->bitmap && g->width > 0 && g->height > 0) {
            int32_t gx = round_26_6(static_cast<int32_t>(pen_x + pos[i].x_offset)) + g->left;
            int32_t gy = round_26_6(static_cast<int32_t>(pen_y - pos[i].y_offset)) - g->top;

            Rect glyph_rect{gx, gy, static_cast<int32_t>(g->width),
                            static_cast<int32_t>(g->height)};
            Rect visible = glyph_rect.intersect(canvas.clip());
            if (!visible.empty()) {
                int32_t x_end = static_cast<int32_t>(visible.right());
                int32_t y_end = static_cast<int32_t>(visible.bottom());
                for (int32_t py = visible.y; py < y_end; py++) {
                    const uint8_t *src_row =
                        g->bitmap + static_cast<size_t>(py - gy) * static_cast<size_t>(g->width);
                    for (int32_t px = visible.x; px < x_end; px++) {
                        uint8_t cov = src_row[px - gx];
                        if (cov > 0) {
                            canvas.blend_pixel_cov(px, py, color, cov);
                        }
                    }
                }
            }
        }
        pen_x += pos[i].x_advance;
        pen_y -= pos[i].y_advance;
    }
}

TextMetrics Font::layout_text(Canvas *canvas, int32_t x, int32_t y, const char *utf8, size_t len,
                              Color color, const TextOptions &opts) const {
    TextMetrics out{0, 0, 0};
    if (!valid() || !utf8 || len == 0) {
        return out;
    }

    int32_t eff_lh = opts.line_height > 0 ? opts.line_height : line_height_;
    LineList lines;

    size_t pos = 0;
    while (pos <= len) {
        size_t para_start = pos;
        while (pos < len && utf8[pos] != '\n') {
            pos++;
        }
        size_t para_end = pos;
        if (para_end > para_start && utf8[para_end - 1] == '\r') {
            para_end--;
        }
        bool has_newline = (pos < len && utf8[pos] == '\n');
        if (has_newline) {
            pos++;
        }

        size_t para_len = para_end - para_start;
        if (opts.max_width <= 0 || para_len == 0) {
            int32_t w = shape_line(utf8 + para_start, para_len, opts.kerning);
            if (!lines.push(para_start, para_len, w)) {
                return out;
            }
        } else {
            /* Word-wrap paragraph within opts.max_width, falling back to codepoint breaks. */
            size_t line_start = para_start;
            while (line_start < para_end) {
                size_t scan = line_start;
                size_t best_end = line_start;
                int32_t best_w = 0;

                while (scan < para_end) {
                    size_t tok_end = scan;
                    uint32_t cp = 0;
                    size_t step = utf8_decode(utf8 + tok_end, para_end - tok_end, &cp);
                    bool spaces = is_space_cp(cp);
                    tok_end += step;
                    while (tok_end < para_end) {
                        uint32_t next_cp = 0;
                        size_t nstep = utf8_decode(utf8 + tok_end, para_end - tok_end, &next_cp);
                        if (is_space_cp(next_cp) != spaces) {
                            break;
                        }
                        tok_end += nstep;
                    }

                    size_t trimmed_len = trim_trailing_spaces(utf8 + line_start, tok_end - line_start);
                    int32_t cand_w = shape_line(utf8 + line_start, trimmed_len, opts.kerning);
                    if (cand_w <= opts.max_width) {
                        best_end = tok_end;
                        best_w = cand_w;
                        scan = tok_end;
                    } else {
                        break;
                    }
                }

                if (best_end > line_start) {
                    size_t slice_len = trim_trailing_spaces(utf8 + line_start, best_end - line_start);
                    int32_t slice_w = best_w;
                    if (!lines.push(line_start, slice_len, slice_w)) {
                        return out;
                    }
                    line_start = best_end;
                    /* Skip leading spaces at the start of the wrapped continuation line. */
                    while (line_start < para_end &&
                           (utf8[line_start] == ' ' || utf8[line_start] == '\t')) {
                        line_start++;
                    }
                } else {
                    /* Single token wider than max_width: break at UTF-8 codepoint boundary. */
                    size_t cur = line_start;
                    size_t last_fit = line_start;
                    int32_t last_w = 0;
                    while (cur < para_end) {
                        uint32_t cp = 0;
                        size_t step = utf8_decode(utf8 + cur, para_end - cur, &cp);
                        size_t next = cur + step;
                        int32_t w = shape_line(utf8 + line_start, next - line_start, opts.kerning);
                        if (w <= opts.max_width || last_fit == line_start) {
                            last_fit = next;
                            last_w = w;
                            cur = next;
                            if (w > opts.max_width) {
                                break;
                            }
                        } else {
                            break;
                        }
                    }
                    if (!lines.push(line_start, last_fit - line_start, last_w)) {
                        return out;
                    }
                    line_start = last_fit;
                }
            }
        }

        if (!has_newline) {
            break;
        }
    }

    int32_t max_line_w = 0;
    for (size_t i = 0; i < lines.count; i++) {
        if (lines.items[i].width > max_line_w) {
            max_line_w = lines.items[i].width;
        }
    }
    out.width = max_line_w;
    out.line_count = static_cast<int32_t>(lines.count);
    out.height = static_cast<int32_t>(lines.count) * eff_lh;

    if (canvas) {
        int32_t box_w = opts.max_width > 0 ? opts.max_width : max_line_w;
        for (size_t i = 0; i < lines.count; i++) {
            const LineSlice &ln = lines.items[i];
            if (ln.length == 0) {
                continue;
            }
            shape_line(utf8 + ln.offset, ln.length, opts.kerning);
            int32_t lx = x;
            if (opts.align == TextAlign::Center) {
                lx = x + (box_w - ln.width) / 2;
            } else if (opts.align == TextAlign::Right) {
                lx = x + (box_w - ln.width);
            }
            int32_t baseline_y = y + ascent_ + static_cast<int32_t>(i) * eff_lh;
            draw_shaped_line(*canvas, lx, baseline_y, color);
        }
    }

    return out;
}

TextMetrics Font::measure_text(const char *utf8, size_t len, const TextOptions &opts) const {
    return layout_text(nullptr, 0, 0, utf8, len, Color{0, 0, 0, 0}, opts);
}

TextMetrics Font::measure_text(const char *utf8, const TextOptions &opts) const {
    return measure_text(utf8, utf8 ? strlen(utf8) : 0, opts);
}

TextMetrics Font::draw_text(Canvas &canvas, int32_t x, int32_t y, const char *utf8, size_t len,
                            Color color, const TextOptions &opts) const {
    return layout_text(&canvas, x, y, utf8, len, color, opts);
}

TextMetrics Font::draw_text(Canvas &canvas, int32_t x, int32_t y, const char *utf8, Color color,
                            const TextOptions &opts) const {
    return draw_text(canvas, x, y, utf8, utf8 ? strlen(utf8) : 0, color, opts);
}

} // namespace gfx
