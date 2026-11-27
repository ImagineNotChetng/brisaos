#include "image.hpp"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <jpeglib.h>
#include <png.h>

static constexpr int32_t SCENE_W = 128;
static constexpr int32_t SCENE_H = 64;

struct MemBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
};

static void png_mem_write(png_structp png_ptr, png_bytep bytes, png_size_t count) {
    MemBuf *mb = static_cast<MemBuf *>(png_get_io_ptr(png_ptr));
    if (mb->len + count > mb->cap) {
        size_t next_cap = mb->cap ? mb->cap * 2 : 1024;
        while (next_cap < mb->len + count) {
            next_cap *= 2;
        }
        uint8_t *p = static_cast<uint8_t *>(realloc(mb->data, next_cap));
        assert(p != nullptr);
        mb->data = p;
        mb->cap = next_cap;
    }
    memcpy(mb->data + mb->len, bytes, count);
    mb->len += count;
}

static void png_mem_flush(png_structp) {}

/* Encodes an RGBA or RGB or grayscale or palette PNG in memory using libpng. */
static MemBuf encode_test_png(int w, int h, int color_type, int interlace, const uint8_t *rows,
                              int stride, const png_color *pal = nullptr, int pal_n = 0,
                              const png_byte *trns = nullptr, int trns_n = 0) {
    MemBuf out{nullptr, 0, 0};
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png_create_info_struct(png);
    assert(png && info);
    assert(setjmp(png_jmpbuf(png)) == 0);

    png_set_write_fn(png, &out, png_mem_write, png_mem_flush);
    png_set_IHDR(png, info, static_cast<png_uint_32>(w), static_cast<png_uint_32>(h), 8, color_type,
                 interlace, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    if (pal && pal_n > 0) {
        png_set_PLTE(png, info, pal, pal_n);
    }
    if (trns && trns_n > 0) {
        png_set_tRNS(png, info, const_cast<png_bytep>(trns), trns_n, nullptr);
    }
    png_write_info(png, info);

    png_bytep *ptrs = static_cast<png_bytep *>(malloc(static_cast<size_t>(h) * sizeof(png_bytep)));
    assert(ptrs != nullptr);
    for (int y = 0; y < h; y++) {
        ptrs[y] = const_cast<png_bytep>(rows + y * stride);
    }
    png_write_image(png, ptrs);
    png_write_end(png, nullptr);
    free(ptrs);
    png_destroy_write_struct(&png, &info);
    return out;
}

/* Encodes a baseline or progressive RGB/grayscale JPEG in memory using libjpeg. */
static MemBuf encode_test_jpeg(int w, int h, int components, bool progressive, int quality,
                               const uint8_t *pixels) {
    struct jpeg_compress_struct cinfo;
    struct jpeg_error_mgr jerr;
    memset(&cinfo, 0, sizeof(cinfo));
    cinfo.err = jpeg_std_error(&jerr);
    jpeg_create_compress(&cinfo);

    unsigned char *out_buf = nullptr;
    unsigned long out_size = 0;
    jpeg_mem_dest(&cinfo, &out_buf, &out_size);

    cinfo.image_width = static_cast<JDIMENSION>(w);
    cinfo.image_height = static_cast<JDIMENSION>(h);
    cinfo.input_components = components;
    cinfo.in_color_space = (components == 1) ? JCS_GRAYSCALE : JCS_RGB;
    jpeg_set_defaults(&cinfo);
    jpeg_set_quality(&cinfo, quality, TRUE);
    if (progressive) {
        jpeg_simple_progression(&cinfo);
    }
    jpeg_start_compress(&cinfo, TRUE);

    while (cinfo.next_scanline < cinfo.image_height) {
        JSAMPROW row[1] = {
            const_cast<JSAMPROW>(pixels + static_cast<size_t>(cinfo.next_scanline) * w * components)
        };
        jpeg_write_scanlines(&cinfo, row, 1);
    }
    jpeg_finish_compress(&cinfo);
    jpeg_destroy_compress(&cinfo);
    return MemBuf{out_buf, static_cast<size_t>(out_size), static_cast<size_t>(out_size)};
}

static bool write_ppm_p3(const char *path, const uint32_t *pixels, int32_t w, int32_t h) {
    FILE *f = fopen(path, "w");
    if (!f) {
        return false;
    }
    fprintf(f, "P3\n%d %d\n255\n", w, h);
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            uint32_t px = pixels[y * w + x];
            fprintf(f, "%u %u %u%c", (px >> 16) & 0xffu, (px >> 8) & 0xffu, px & 0xffu,
                    (x + 1 == w) ? '\n' : ' ');
        }
    }
    return fclose(f) == 0;
}

static bool compare_with_ref_ppm(const char *path, const uint32_t *pixels, int32_t w, int32_t h) {
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[FAIL] missing reference image: %s\n", path);
        return false;
    }
    char magic[8] = {0};
    int rw = 0, rh = 0, maxv = 0;
    if (fscanf(f, "%7s %d %d %d", magic, &rw, &rh, &maxv) != 4 || strcmp(magic, "P3") != 0 ||
        rw != w || rh != h || maxv != 255) {
        fprintf(stderr, "[FAIL] invalid PPM header in %s\n", path);
        fclose(f);
        return false;
    }
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            unsigned r = 0, g = 0, b = 0;
            if (fscanf(f, "%u %u %u", &r, &g, &b) != 3) {
                fprintf(stderr, "[FAIL] truncated pixel data in %s at (%d,%d)\n", path, x, y);
                fclose(f);
                return false;
            }
            uint32_t got = pixels[y * w + x] & 0x00ffffffu;
            uint32_t exp = ((r & 0xffu) << 16) | ((g & 0xffu) << 8) | (b & 0xffu);
            if (got != exp) {
                fprintf(stderr, "[FAIL] %s mismatch at (%d,%d): expected #%06x, got #%06x\n", path,
                        x, y, exp, got);
                fclose(f);
                return false;
            }
        }
    }
    fclose(f);
    return true;
}

static const char *TEST_SVG_ICON =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 48 48\" width=\"48\" height=\"48\">"
    "<defs><linearGradient id=\"g\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">"
    "<stop offset=\"0%\" stop-color=\"#38bdf8\"/>"
    "<stop offset=\"100%\" stop-color=\"#2563eb\"/>"
    "</linearGradient></defs>"
    "<rect x=\"4\" y=\"4\" width=\"40\" height=\"40\" rx=\"10\" fill=\"url(#g)\"/>"
    "<circle cx=\"24\" cy=\"24\" r=\"10\" fill=\"#ffffff\" fill-opacity=\"0.85\"/>"
    "</svg>";

static void test_png_variants(void) {
    /* 1. RGBA interlaced PNG. */
    uint8_t rgba[4 * 4 * 4];
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            int i = (y * 4 + x) * 4;
            rgba[i + 0] = static_cast<uint8_t>(x * 80);
            rgba[i + 1] = static_cast<uint8_t>(y * 80);
            rgba[i + 2] = 200;
            rgba[i + 3] = (x == 0 && y == 0) ? 0 : ((x == 3 && y == 3) ? 128 : 255);
        }
    }
    MemBuf mb = encode_test_png(4, 4, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_ADAM7, rgba, 16);
    assert(gfx::detect_image_format(mb.data, mb.len) == gfx::ImageFormat::Png);

    gfx::Image img;
    assert(img.load_memory(mb.data, mb.len));
    assert(img.width() == 4 && img.height() == 4);
    assert(img.get_pixel(0, 0) == 0x000000c8u);
    assert(img.get_pixel(3, 3) == 0x80f0f0c8u);
    assert(img.get_pixel(1, 2) == 0xff50a0c8u);
    free(mb.data);

    /* 2. Palette + tRNS PNG. */
    png_color pal[2] = {{255, 0, 0}, {0, 255, 0}};
    png_byte trns[2] = {64, 255};
    uint8_t idx[4] = {0, 1, 1, 0};
    MemBuf pmb =
        encode_test_png(2, 2, PNG_COLOR_TYPE_PALETTE, PNG_INTERLACE_NONE, idx, 2, pal, 2, trns, 2);
    assert(img.load_png_memory(pmb.data, pmb.len));
    assert(img.get_pixel(0, 0) == 0x40ff0000u);
    assert(img.get_pixel(1, 0) == 0xff00ff00u);
    free(pmb.data);

    /* 3. Grayscale PNG via file on disk. */
    uint8_t gray[4] = {0, 128, 200, 255};
    MemBuf gmb = encode_test_png(2, 2, PNG_COLOR_TYPE_GRAY, PNG_INTERLACE_NONE, gray, 2);
    char tmp_path[64];
    snprintf(tmp_path, sizeof(tmp_path), "/tmp/winlinux_test_%d.png", static_cast<int>(getpid()));
    FILE *f = fopen(tmp_path, "wb");
    assert(f != nullptr);
    assert(fwrite(gmb.data, 1, gmb.len, f) == gmb.len);
    fclose(f);
    free(gmb.data);

    assert(img.load_file(tmp_path));
    unlink(tmp_path);
    assert(img.get_pixel(0, 0) == 0xff000000u);
    assert(img.get_pixel(1, 0) == 0xff808080u);
    assert(img.get_pixel(1, 1) == 0xffffffffu);
}

static void test_jpeg_variants(void) {
    /* 1. Baseline RGB JPEG (solid green block). */
    uint8_t rgb[16 * 16 * 3];
    for (int i = 0; i < 16 * 16; i++) {
        rgb[i * 3 + 0] = 30;
        rgb[i * 3 + 1] = 200;
        rgb[i * 3 + 2] = 70;
    }
    MemBuf jmb = encode_test_jpeg(16, 16, 3, false, 95, rgb);
    assert(gfx::detect_image_format(jmb.data, jmb.len) == gfx::ImageFormat::Jpeg);

    gfx::Image img;
    assert(img.load_memory(jmb.data, jmb.len));
    assert(img.width() == 16 && img.height() == 16);
    uint32_t center = img.get_pixel(8, 8);
    assert(((center >> 24) & 0xffu) == 255u);
    assert(abs(static_cast<int>((center >> 16) & 0xffu) - 30) <= 5);
    assert(abs(static_cast<int>((center >> 8) & 0xffu) - 200) <= 5);
    assert(abs(static_cast<int>(center & 0xffu) - 70) <= 5);
    free(jmb.data);

    /* 2. Progressive grayscale JPEG. */
    uint8_t gray[16 * 16];
    memset(gray, 180, sizeof(gray));
    MemBuf pmb = encode_test_jpeg(16, 16, 1, true, 90, gray);
    assert(img.load_jpeg_memory(pmb.data, pmb.len));
    assert(img.width() == 16 && img.height() == 16);
    uint32_t gpx = img.get_pixel(8, 8);
    assert(abs(static_cast<int>((gpx >> 16) & 0xffu) - 180) <= 4);
    assert(((gpx >> 16) & 0xffu) == ((gpx >> 8) & 0xffu));
    free(pmb.data);
}

static void test_svg_loading(void) {
    size_t len = strlen(TEST_SVG_ICON);
    assert(gfx::detect_image_format(reinterpret_cast<const uint8_t *>(TEST_SVG_ICON), len) ==
           gfx::ImageFormat::Svg);

    /* Natural size 48x48. */
    gfx::Image icon48;
    assert(icon48.load_memory(reinterpret_cast<const uint8_t *>(TEST_SVG_ICON), len));
    assert(icon48.width() == 48 && icon48.height() == 48);
    /* Outer corner outside rx=10 rounded rect must be transparent. */
    assert(((icon48.get_pixel(0, 0) >> 24) & 0xffu) == 0u);
    /* Center inside white circle over blue gradient must be bright and opaque. */
    uint32_t mid = icon48.get_pixel(24, 24);
    assert(((mid >> 24) & 0xffu) == 255u);
    assert(((mid >> 16) & 0xffu) > 200u);

    /* Explicit scaled rasterization to 24x24 and aspect-preserving target_h=0. */
    gfx::Image icon24;
    assert(icon24.load_svg_memory(TEST_SVG_ICON, len, 24, 0));
    assert(icon24.width() == 24 && icon24.height() == 24);
    assert(((icon24.get_pixel(12, 12) >> 16) & 0xffu) > 200u);

    /* Non-square SVG aspect preservation. */
    const char *wide_svg =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 50\">"
        "<rect width=\"100\" height=\"50\" fill=\"#ff0000\"/></svg>";
    gfx::Image wide;
    assert(wide.load_svg_memory(wide_svg, strlen(wide_svg), 40, 0));
    assert(wide.width() == 40 && wide.height() == 20);
    assert(wide.get_pixel(20, 10) == 0xffff0000u);
}

static void test_corrupt_inputs(void) {
    gfx::Image img;
    const uint8_t bad_png[16] = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a, 0, 0, 0, 13};
    assert(!img.load_png_memory(bad_png, sizeof(bad_png)));
    assert(!img.valid());

    const uint8_t bad_jpg[12] = {0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0, 1};
    assert(!img.load_jpeg_memory(bad_jpg, sizeof(bad_jpg)));
    assert(!img.valid());

    const char *bad_svg = "not valid xml at all";
    assert(!img.load_svg_memory(bad_svg, strlen(bad_svg)));
    assert(!img.valid());

    assert(!img.load_file("/tmp/definitely_missing_winlinux_img.png"));
    assert(!img.valid());
}

static void render_scene_image_blit(uint32_t *buf) {
    gfx::Canvas c(buf, SCENE_W, SCENE_H);
    c.clear(gfx::Color::rgb(24, 28, 36));

    /* 1. SVG icon rendered at 44x44 on the left. */
    gfx::Image svg;
    assert(svg.load_svg_memory(TEST_SVG_ICON, strlen(TEST_SVG_ICON), 44, 44));
    gfx::blit_image(c, 8, 10, svg);

    /* 2. PNG with diagonal alpha gradient blitted in the middle. */
    uint8_t png_rgba[24 * 24 * 4];
    for (int y = 0; y < 24; y++) {
        for (int x = 0; x < 24; x++) {
            int i = (y * 24 + x) * 4;
            png_rgba[i + 0] = 240;
            png_rgba[i + 1] = static_cast<uint8_t>(60 + y * 7);
            png_rgba[i + 2] = 40;
            png_rgba[i + 3] = static_cast<uint8_t>(40 + (x + y) * 4);
        }
    }
    MemBuf pmb = encode_test_png(24, 24, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE, png_rgba, 24 * 4);
    gfx::Image png;
    assert(png.load_png_memory(pmb.data, pmb.len));
    free(pmb.data);
    gfx::blit_image_scaled(c, gfx::Rect{56, 12, 32, 40}, png);

    /* 3. JPEG checkerboard blitted on the right with clipping. */
    uint8_t jpg_rgb[16 * 16 * 3];
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            int i = (y * 16 + x) * 3;
            bool hi = ((x / 4) + (y / 4)) % 2 == 0;
            jpg_rgb[i + 0] = hi ? 235 : 45;
            jpg_rgb[i + 1] = hi ? 200 : 120;
            jpg_rgb[i + 2] = hi ? 60 : 210;
        }
    }
    MemBuf jmb = encode_test_jpeg(16, 16, 3, false, 95, jpg_rgb);
    gfx::Image jpg;
    assert(jpg.load_jpeg_memory(jmb.data, jmb.len));
    free(jmb.data);
    c.set_clip(gfx::Rect{92, 10, 28, 44});
    gfx::blit_image_scaled(c, gfx::Rect{90, 8, 36, 48}, jpg);
    c.reset_clip();
}

int main(int argc, char **argv) {
    bool update_refs = (argc == 2 && strcmp(argv[1], "--update-refs") == 0);

    test_png_variants();
    printf("[PASS] test_png_variants\n");

    test_jpeg_variants();
    printf("[PASS] test_jpeg_variants\n");

    test_svg_loading();
    printf("[PASS] test_svg_loading\n");

    test_corrupt_inputs();
    printf("[PASS] test_corrupt_inputs\n");

    uint32_t scene[SCENE_W * SCENE_H];
    render_scene_image_blit(scene);

    /* Verify right-side clipping left border pixels untouched. */
    uint32_t bg = gfx::Color::rgb(24, 28, 36).to_argb();
    for (int32_t y = 0; y < SCENE_H; y++) {
        assert(scene[y * SCENE_W + 124] == bg);
    }

    const char *ref_path = "tests/ref/image_blit.ppm";
    if (update_refs) {
        if (!write_ppm_p3(ref_path, scene, SCENE_W, SCENE_H)) {
            fprintf(stderr, "[FAIL] could not write %s\n", ref_path);
            return 1;
        }
        printf("[UPDATED] %s\n", ref_path);
    } else {
        if (!compare_with_ref_ppm(ref_path, scene, SCENE_W, SCENE_H)) {
            return 1;
        }
        printf("[PASS] reference image match: image_blit\n");
    }

    printf("All image loading unit tests passed.\n");
    return 0;
}
