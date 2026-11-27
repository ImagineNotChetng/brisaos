#ifndef WINLINUX_GFX_IMAGE_HPP
#define WINLINUX_GFX_IMAGE_HPP

#include "canvas.hpp"

#include <stddef.h>
#include <stdint.h>

namespace gfx {

constexpr int32_t MAX_IMAGE_DIM = 16384;
constexpr uint64_t MAX_IMAGE_PIXELS = 64ull * 1024ull * 1024ull;

enum class ImageFormat : uint8_t {
    Unknown = 0,
    Png = 1,
    Jpeg = 2,
    Svg = 3,
};

/* Inspects magic bytes / XML header to identify PNG, JPEG, or SVG data. */
ImageFormat detect_image_format(const uint8_t *data, size_t size);

/* Owning straight-alpha ARGB8888 (0xAARRGGBB) pixel image. */
class Image {
  public:
    Image();
    ~Image();

    Image(const Image &) = delete;
    Image &operator=(const Image &) = delete;
    Image(Image &&other) noexcept;
    Image &operator=(Image &&other) noexcept;

    /* Allocates a zero-initialized width x height ARGB8888 image. */
    bool allocate(int32_t width, int32_t height);

    /* Releases pixel memory and resets dimensions to 0. */
    void reset();

    /* Decodes a PNG image (RGB, RGBA, grayscale, palette+tRNS, 16-bit, interlaced). */
    bool load_png_memory(const uint8_t *data, size_t size);
    bool load_png_file(const char *path);

    /* Decodes a JPEG image (baseline, progressive, grayscale, RGB). */
    bool load_jpeg_memory(const uint8_t *data, size_t size);
    bool load_jpeg_file(const char *path);

    /* Rasterizes an SVG document. target_w/target_h == 0 uses intrinsic size or keeps aspect. */
    bool load_svg_memory(const char *svg_data, size_t size, int32_t target_w = 0,
                         int32_t target_h = 0);
    bool load_svg_file(const char *path, int32_t target_w = 0, int32_t target_h = 0);

    /* Auto-detects PNG, JPEG, or SVG from file/memory contents. */
    bool load_memory(const uint8_t *data, size_t size, int32_t svg_w = 0, int32_t svg_h = 0);
    bool load_file(const char *path, int32_t svg_w = 0, int32_t svg_h = 0);

    bool valid() const { return pixels_ != nullptr && width_ > 0 && height_ > 0; }
    int32_t width() const { return width_; }
    int32_t height() const { return height_; }
    uint32_t *pixels() { return pixels_; }
    const uint32_t *pixels() const { return pixels_; }
    uint32_t get_pixel(int32_t x, int32_t y) const;

  private:
    uint32_t *pixels_;
    int32_t width_;
    int32_t height_;
};

/* Alpha-blends img onto canvas at (dst_x, dst_y), respecting canvas.clip(). */
void blit_image(Canvas &canvas, int32_t dst_x, int32_t dst_y, const Image &img);

/* Scales img with bilinear filtering into dst_rect on canvas, respecting canvas.clip(). */
void blit_image_scaled(Canvas &canvas, Rect dst_rect, const Image &img);

} // namespace gfx

#endif
