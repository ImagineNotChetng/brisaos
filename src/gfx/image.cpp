#include "image.hpp"

#define PLUTOVG_BUILD_STATIC
#define PLUTOSVG_BUILD_STATIC
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jpeglib.h>
#include <plutosvg.h>
#include <png.h>

namespace gfx {

namespace {

constexpr size_t MAX_IMAGE_FILE_BYTES = 64u * 1024u * 1024u;

bool valid_dimensions(int64_t w, int64_t h) {
    if (w <= 0 || h <= 0 || w > MAX_IMAGE_DIM || h > MAX_IMAGE_DIM) {
        return false;
    }
    return static_cast<uint64_t>(w) * static_cast<uint64_t>(h) <= MAX_IMAGE_PIXELS;
}

uint8_t *read_whole_file(const char *path, size_t *out_size) {
    if (!path || !out_size) {
        return nullptr;
    }
    *out_size = 0;
    FILE *f = fopen(path, "rb");
    if (!f) {
        return nullptr;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return nullptr;
    }
    long sz = ftell(f);
    if (sz <= 0 || static_cast<size_t>(sz) > MAX_IMAGE_FILE_BYTES) {
        fclose(f);
        return nullptr;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return nullptr;
    }
    uint8_t *buf = static_cast<uint8_t *>(malloc(static_cast<size_t>(sz)));
    if (!buf) {
        fclose(f);
        return nullptr;
    }
    size_t n = fread(buf, 1, static_cast<size_t>(sz), f);
    fclose(f);
    if (n != static_cast<size_t>(sz)) {
        free(buf);
        return nullptr;
    }
    *out_size = n;
    return buf;
}

struct PngMemReader {
    const uint8_t *data;
    size_t size;
    size_t pos;
};

void png_read_from_mem(png_structp png_ptr, png_bytep out, png_size_t count) {
    PngMemReader *r = static_cast<PngMemReader *>(png_get_io_ptr(png_ptr));
    if (!r || count > r->size - r->pos) {
        png_error(png_ptr, "truncated PNG stream");
        return;
    }
    memcpy(out, r->data + r->pos, count);
    r->pos += count;
}

void png_silent_warning(png_structp, png_const_charp) {}

void png_silent_error(png_structp png_ptr, png_const_charp) {
    longjmp(png_jmpbuf(png_ptr), 1);
}

struct JpegErrMgr {
    struct jpeg_error_mgr pub;
    jmp_buf jmp;
};

void jpeg_error_exit_cb(j_common_ptr cinfo) {
    JpegErrMgr *mgr = reinterpret_cast<JpegErrMgr *>(cinfo->err);
    longjmp(mgr->jmp, 1);
}

void jpeg_output_message_cb(j_common_ptr) {}

/* Converts premultiplied ARGB32 (plutovg surface format) to straight-alpha ARGB8888. */
uint32_t unpremultiply_argb(uint32_t pm) {
    uint32_t a = (pm >> 24) & 0xffu;
    if (a == 0u) {
        return 0u;
    }
    if (a == 255u) {
        return pm;
    }
    uint32_t r = ((pm >> 16) & 0xffu) * 255u + (a / 2u);
    uint32_t g = ((pm >> 8) & 0xffu) * 255u + (a / 2u);
    uint32_t b = (pm & 0xffu) * 255u + (a / 2u);
    r /= a;
    g /= a;
    b /= a;
    if (r > 255u) r = 255u;
    if (g > 255u) g = 255u;
    if (b > 255u) b = 255u;
    return (a << 24) | (r << 16) | (g << 8) | b;
}

/* Bilinearly samples a straight-alpha image in premultiplied space to avoid dark edge halos. */
Color sample_bilinear(const Image &img, float sx, float sy) {
    int32_t w = img.width();
    int32_t h = img.height();
    if (sx < 0.0f) sx = 0.0f;
    if (sy < 0.0f) sy = 0.0f;
    float max_x = static_cast<float>(w - 1);
    float max_y = static_cast<float>(h - 1);
    if (sx > max_x) sx = max_x;
    if (sy > max_y) sy = max_y;

    int32_t x0 = static_cast<int32_t>(floorf(sx));
    int32_t y0 = static_cast<int32_t>(floorf(sy));
    int32_t x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
    int32_t y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
    float fx = sx - static_cast<float>(x0);
    float fy = sy - static_cast<float>(y0);

    float w00 = (1.0f - fx) * (1.0f - fy);
    float w10 = fx * (1.0f - fy);
    float w01 = (1.0f - fx) * fy;
    float w11 = fx * fy;

    const uint32_t *px = img.pixels();
    uint32_t c00 = px[static_cast<size_t>(y0) * w + x0];
    uint32_t c10 = px[static_cast<size_t>(y0) * w + x1];
    uint32_t c01 = px[static_cast<size_t>(y1) * w + x0];
    uint32_t c11 = px[static_cast<size_t>(y1) * w + x1];

    auto accum = [](uint32_t p, float wt, float &pa, float &pr, float &pg, float &pb) {
        float a = static_cast<float>((p >> 24) & 0xffu) * (1.0f / 255.0f);
        float aw = a * wt;
        pa += aw;
        pr += static_cast<float>((p >> 16) & 0xffu) * aw;
        pg += static_cast<float>((p >> 8) & 0xffu) * aw;
        pb += static_cast<float>(p & 0xffu) * aw;
    };

    float pa = 0.0f, pr = 0.0f, pg = 0.0f, pb = 0.0f;
    accum(c00, w00, pa, pr, pg, pb);
    accum(c10, w10, pa, pr, pg, pb);
    accum(c01, w01, pa, pr, pg, pb);
    accum(c11, w11, pa, pr, pg, pb);

    if (pa <= 0.0001f) {
        return Color::rgba(0, 0, 0, 0);
    }
    auto clamp_u8 = [](float v) -> uint8_t {
        if (v < 0.0f) return 0;
        if (v > 255.0f) return 255;
        return static_cast<uint8_t>(v + 0.5f);
    };
    return Color::rgba(clamp_u8(pr / pa), clamp_u8(pg / pa), clamp_u8(pb / pa),
                       clamp_u8(pa * 255.0f));
}

} // namespace

ImageFormat detect_image_format(const uint8_t *data, size_t size) {
    if (!data || size < 3) {
        return ImageFormat::Unknown;
    }
    static constexpr uint8_t PNG_SIG[8] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    if (size >= 8 && memcmp(data, PNG_SIG, 8) == 0) {
        return ImageFormat::Png;
    }
    if (data[0] == 0xffu && data[1] == 0xd8u && data[2] == 0xffu) {
        return ImageFormat::Jpeg;
    }
    size_t i = 0;
    if (size >= 3 && data[0] == 0xefu && data[1] == 0xbbu && data[2] == 0xbfu) {
        i = 3;
    }
    while (i < size && (data[i] == ' ' || data[i] == '\t' || data[i] == '\r' || data[i] == '\n')) {
        i++;
    }
    if (i < size && data[i] == '<') {
        size_t rem = size - i;
        size_t scan = rem < 512 ? rem : 512;
        for (size_t j = 0; j + 4 <= scan; j++) {
            if (memcmp(data + i + j, "<svg", 4) == 0 || memcmp(data + i + j, "<SVG", 4) == 0) {
                return ImageFormat::Svg;
            }
        }
    }
    return ImageFormat::Unknown;
}

Image::Image() : pixels_(nullptr), width_(0), height_(0) {}

Image::~Image() {
    reset();
}

Image::Image(Image &&other) noexcept
    : pixels_(other.pixels_), width_(other.width_), height_(other.height_) {
    other.pixels_ = nullptr;
    other.width_ = 0;
    other.height_ = 0;
}

Image &Image::operator=(Image &&other) noexcept {
    if (this != &other) {
        reset();
        pixels_ = other.pixels_;
        width_ = other.width_;
        height_ = other.height_;
        other.pixels_ = nullptr;
        other.width_ = 0;
        other.height_ = 0;
    }
    return *this;
}

bool Image::allocate(int32_t width, int32_t height) {
    reset();
    if (!valid_dimensions(width, height)) {
        return false;
    }
    size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
    pixels_ = static_cast<uint32_t *>(calloc(count, sizeof(uint32_t)));
    if (!pixels_) {
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

void Image::reset() {
    free(pixels_);
    pixels_ = nullptr;
    width_ = 0;
    height_ = 0;
}

uint32_t Image::get_pixel(int32_t x, int32_t y) const {
    if (!valid() || x < 0 || y < 0 || x >= width_ || y >= height_) {
        return 0;
    }
    return pixels_[static_cast<size_t>(y) * static_cast<size_t>(width_) + static_cast<size_t>(x)];
}

bool Image::load_png_memory(const uint8_t *data, size_t size) {
    reset();
    if (!data || size < 8 || png_sig_cmp(data, 0, 8) != 0) {
        return false;
    }

    png_structp png_ptr =
        png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, png_silent_error, png_silent_warning);
    if (!png_ptr) {
        return false;
    }
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) {
        png_destroy_read_struct(&png_ptr, nullptr, nullptr);
        return false;
    }

    uint8_t *volatile rgba_buf = nullptr;
    png_bytep *volatile row_ptrs = nullptr;

    if (setjmp(png_jmpbuf(png_ptr)) != 0) {
        free(row_ptrs);
        free(rgba_buf);
        png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
        reset();
        return false;
    }

    PngMemReader reader{data, size, 0};
    png_set_read_fn(png_ptr, &reader, png_read_from_mem);
    png_set_user_limits(png_ptr, static_cast<png_uint_32>(MAX_IMAGE_DIM),
                        static_cast<png_uint_32>(MAX_IMAGE_DIM));
    png_read_info(png_ptr, info_ptr);

    png_uint_32 w = png_get_image_width(png_ptr, info_ptr);
    png_uint_32 h = png_get_image_height(png_ptr, info_ptr);
    if (!valid_dimensions(w, h)) {
        png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
        return false;
    }

    png_byte color_type = png_get_color_type(png_ptr, info_ptr);
    png_byte bit_depth = png_get_bit_depth(png_ptr, info_ptr);

    if (bit_depth == 16) {
        png_set_strip_16(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_palette_to_rgb(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8) {
        png_set_expand_gray_1_2_4_to_8(png_ptr);
    }
    if (png_get_valid(png_ptr, info_ptr, PNG_INFO_tRNS)) {
        png_set_tRNS_to_alpha(png_ptr);
    }
    if (color_type == PNG_COLOR_TYPE_RGB || color_type == PNG_COLOR_TYPE_GRAY ||
        color_type == PNG_COLOR_TYPE_PALETTE) {
        png_set_filler(png_ptr, 0xff, PNG_FILLER_AFTER);
    }
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA) {
        png_set_gray_to_rgb(png_ptr);
    }
    png_read_update_info(png_ptr, info_ptr);

    size_t rowbytes = png_get_rowbytes(png_ptr, info_ptr);
    if (rowbytes != static_cast<size_t>(w) * 4u) {
        png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
        return false;
    }

    rgba_buf = static_cast<uint8_t *>(malloc(rowbytes * static_cast<size_t>(h)));
    row_ptrs = static_cast<png_bytep *>(malloc(static_cast<size_t>(h) * sizeof(png_bytep)));
    if (!rgba_buf || !row_ptrs) {
        free(row_ptrs);
        free(rgba_buf);
        png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
        return false;
    }
    for (png_uint_32 y = 0; y < h; y++) {
        row_ptrs[y] = rgba_buf + static_cast<size_t>(y) * rowbytes;
    }

    png_read_image(png_ptr, row_ptrs);
    png_read_end(png_ptr, nullptr);

    bool alloc_ok = allocate(static_cast<int32_t>(w), static_cast<int32_t>(h));
    if (alloc_ok) {
        size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
        for (size_t i = 0; i < total; i++) {
            uint8_t r = rgba_buf[i * 4 + 0];
            uint8_t g = rgba_buf[i * 4 + 1];
            uint8_t b = rgba_buf[i * 4 + 2];
            uint8_t a = rgba_buf[i * 4 + 3];
            pixels_[i] = Color::rgba(r, g, b, a).to_argb();
        }
    }

    free(row_ptrs);
    free(rgba_buf);
    png_destroy_read_struct(&png_ptr, &info_ptr, nullptr);
    return alloc_ok;
}

bool Image::load_png_file(const char *path) {
    size_t sz = 0;
    uint8_t *buf = read_whole_file(path, &sz);
    if (!buf) {
        reset();
        return false;
    }
    bool ok = load_png_memory(buf, sz);
    free(buf);
    return ok;
}

bool Image::load_jpeg_memory(const uint8_t *data, size_t size) {
    reset();
    if (!data || size < 3 || data[0] != 0xffu || data[1] != 0xd8u) {
        return false;
    }

    struct jpeg_decompress_struct cinfo;
    JpegErrMgr jerr;
    memset(&cinfo, 0, sizeof(cinfo));
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = jpeg_error_exit_cb;
    jerr.pub.output_message = jpeg_output_message_cb;

    uint8_t *volatile scanline = nullptr;

    if (setjmp(jerr.jmp) != 0) {
        free(scanline);
        jpeg_destroy_decompress(&cinfo);
        reset();
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, const_cast<unsigned char *>(data), static_cast<unsigned long>(size));
    if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    cinfo.out_color_space = JCS_RGB;
    jpeg_start_decompress(&cinfo);

    if (!valid_dimensions(cinfo.output_width, cinfo.output_height) ||
        cinfo.output_components != 3) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    int32_t w = static_cast<int32_t>(cinfo.output_width);
    int32_t h = static_cast<int32_t>(cinfo.output_height);
    if (!allocate(w, h)) {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    scanline = static_cast<uint8_t *>(malloc(static_cast<size_t>(w) * 3u));
    if (!scanline) {
        jpeg_destroy_decompress(&cinfo);
        reset();
        return false;
    }

    while (cinfo.output_scanline < cinfo.output_height) {
        uint32_t y = cinfo.output_scanline;
        JSAMPROW row[1] = {scanline};
        jpeg_read_scanlines(&cinfo, row, 1);
        uint32_t *dst = pixels_ + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; x++) {
            uint8_t r = scanline[static_cast<size_t>(x) * 3u + 0];
            uint8_t g = scanline[static_cast<size_t>(x) * 3u + 1];
            uint8_t b = scanline[static_cast<size_t>(x) * 3u + 2];
            dst[x] = Color::rgb(r, g, b).to_argb();
        }
    }

    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    free(scanline);
    return true;
}

bool Image::load_jpeg_file(const char *path) {
    size_t sz = 0;
    uint8_t *buf = read_whole_file(path, &sz);
    if (!buf) {
        reset();
        return false;
    }
    bool ok = load_jpeg_memory(buf, sz);
    free(buf);
    return ok;
}

bool Image::load_svg_memory(const char *svg_data, size_t size, int32_t target_w,
                            int32_t target_h) {
    reset();
    if (!svg_data || size == 0 || size > MAX_IMAGE_FILE_BYTES || target_w < 0 || target_h < 0) {
        return false;
    }

    plutosvg_document_t *doc =
        plutosvg_document_load_from_data(svg_data, static_cast<int>(size), -1.0f, -1.0f, nullptr,
                                         nullptr);
    if (!doc) {
        return false;
    }

    float doc_w = plutosvg_document_get_width(doc);
    float doc_h = plutosvg_document_get_height(doc);

    int32_t out_w = target_w;
    int32_t out_h = target_h;
    if (out_w == 0 && out_h == 0) {
        out_w = static_cast<int32_t>(ceilf(doc_w));
        out_h = static_cast<int32_t>(ceilf(doc_h));
    } else if (out_w > 0 && out_h == 0) {
        out_h = (doc_w > 0.0f && doc_h > 0.0f)
                    ? static_cast<int32_t>(roundf(static_cast<float>(out_w) * (doc_h / doc_w)))
                    : out_w;
    } else if (out_w == 0 && out_h > 0) {
        out_w = (doc_w > 0.0f && doc_h > 0.0f)
                    ? static_cast<int32_t>(roundf(static_cast<float>(out_h) * (doc_w / doc_h)))
                    : out_h;
    }
    if (out_w <= 0) out_w = 1;
    if (out_h <= 0) out_h = 1;

    if (!valid_dimensions(out_w, out_h)) {
        plutosvg_document_destroy(doc);
        return false;
    }

    plutovg_surface_t *surf =
        plutosvg_document_render_to_surface(doc, nullptr, out_w, out_h, nullptr, nullptr, nullptr);
    plutosvg_document_destroy(doc);
    if (!surf) {
        return false;
    }

    int surf_w = plutovg_surface_get_width(surf);
    int surf_h = plutovg_surface_get_height(surf);
    int stride = plutovg_surface_get_stride(surf);
    const uint8_t *src_data = plutovg_surface_get_data(surf);

    if (!src_data || !valid_dimensions(surf_w, surf_h) || !allocate(surf_w, surf_h)) {
        plutovg_surface_destroy(surf);
        return false;
    }

    for (int y = 0; y < surf_h; y++) {
        const uint32_t *src_row =
            reinterpret_cast<const uint32_t *>(src_data + static_cast<size_t>(y) * stride);
        uint32_t *dst_row = pixels_ + static_cast<size_t>(y) * static_cast<size_t>(surf_w);
        for (int x = 0; x < surf_w; x++) {
            dst_row[x] = unpremultiply_argb(src_row[x]);
        }
    }

    plutovg_surface_destroy(surf);
    return true;
}

bool Image::load_svg_file(const char *path, int32_t target_w, int32_t target_h) {
    size_t sz = 0;
    uint8_t *buf = read_whole_file(path, &sz);
    if (!buf) {
        reset();
        return false;
    }
    bool ok = load_svg_memory(reinterpret_cast<const char *>(buf), sz, target_w, target_h);
    free(buf);
    return ok;
}

bool Image::load_memory(const uint8_t *data, size_t size, int32_t svg_w, int32_t svg_h) {
    switch (detect_image_format(data, size)) {
    case ImageFormat::Png:
        return load_png_memory(data, size);
    case ImageFormat::Jpeg:
        return load_jpeg_memory(data, size);
    case ImageFormat::Svg:
        return load_svg_memory(reinterpret_cast<const char *>(data), size, svg_w, svg_h);
    default:
        reset();
        return false;
    }
}

bool Image::load_file(const char *path, int32_t svg_w, int32_t svg_h) {
    size_t sz = 0;
    uint8_t *buf = read_whole_file(path, &sz);
    if (!buf) {
        reset();
        return false;
    }
    bool ok = load_memory(buf, sz, svg_w, svg_h);
    free(buf);
    return ok;
}

void blit_image(Canvas &canvas, int32_t dst_x, int32_t dst_y, const Image &img) {
    if (!img.valid() || canvas.clip().empty()) {
        return;
    }
    Rect dst_rect{dst_x, dst_y, img.width(), img.height()};
    Rect visible = dst_rect.intersect(canvas.clip());
    if (visible.empty()) {
        return;
    }
    int32_t x_end = static_cast<int32_t>(visible.right());
    int32_t y_end = static_cast<int32_t>(visible.bottom());
    const uint32_t *src = img.pixels();
    int32_t src_w = img.width();

    for (int32_t y = visible.y; y < y_end; y++) {
        const uint32_t *srow = src + static_cast<size_t>(y - dst_y) * static_cast<size_t>(src_w);
        for (int32_t x = visible.x; x < x_end; x++) {
            uint32_t spx = srow[x - dst_x];
            uint8_t a = static_cast<uint8_t>((spx >> 24) & 0xffu);
            if (a != 0) {
                canvas.put_pixel(x, y, Color::from_argb(spx));
            }
        }
    }
}

void blit_image_scaled(Canvas &canvas, Rect dst_rect, const Image &img) {
    if (!img.valid() || dst_rect.empty() || canvas.clip().empty()) {
        return;
    }
    if (dst_rect.w == img.width() && dst_rect.h == img.height()) {
        blit_image(canvas, dst_rect.x, dst_rect.y, img);
        return;
    }
    Rect visible = dst_rect.intersect(canvas.clip());
    if (visible.empty()) {
        return;
    }
    int32_t x_end = static_cast<int32_t>(visible.right());
    int32_t y_end = static_cast<int32_t>(visible.bottom());

    float scale_x = static_cast<float>(img.width()) / static_cast<float>(dst_rect.w);
    float scale_y = static_cast<float>(img.height()) / static_cast<float>(dst_rect.h);

    for (int32_t y = visible.y; y < y_end; y++) {
        float sy = (static_cast<float>(y - dst_rect.y) + 0.5f) * scale_y - 0.5f;
        for (int32_t x = visible.x; x < x_end; x++) {
            float sx = (static_cast<float>(x - dst_rect.x) + 0.5f) * scale_x - 0.5f;
            Color c = sample_bilinear(img, sx, sy);
            if (c.a != 0) {
                canvas.put_pixel(x, y, c);
            }
        }
    }
}

} // namespace gfx
