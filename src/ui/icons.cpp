#include "icons.hpp"

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace ui {

namespace {

IconRegistry *g_icon_registry = nullptr;

/* Shipped original BrisaOS PNG icons (MIT license): monochrome UI glyphs + full-color app/OS icons. */
constexpr const char *BUILTIN_ICON_NAMES[] = {
    /* Monochrome tintable UI glyphs (80x80 white-on-transparent PNG masks). */
    "home",
    "settings",
    "search",
    "folder",
    "file",
    "check",
    "close",
    "plus",
    "minus",
    "chevron-down",
    "chevron-right",
    "copy",
    "cut",
    "paste",
    "undo",
    "redo",
    "sun",
    "moon",
    "info",
    "warning",
    "globe",
    "accessibility",
    "menu",
    "star",
    "terminal",
    "apps",
    "volume",
    "volume-mute",
    "network",
    "battery",
    "bell",
    "power",
    "lock",
    "desktop",
    "user",
    /* Full-color OS logo and native app icons (128x128 RGBA PNGs). */
    "brisa-logo",
    "app-explorer",
    "app-terminal",
    "app-settings",
    "app-editor",
    "app-gallery",
    "app-gfxdemo",
};

constexpr size_t BUILTIN_COUNT = sizeof(BUILTIN_ICON_NAMES) / sizeof(BUILTIN_ICON_NAMES[0]);

uint8_t clamp_u8(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return static_cast<uint8_t>(v + 0.5f);
}

bool valid_icon_name(const char *name) {
    if (!name || *name == '\0') {
        return false;
    }
    /* Reject path traversal characters in icon names. */
    if (strchr(name, '/') || strchr(name, '\\') || strstr(name, "..")) {
        return false;
    }
    return true;
}

} // namespace

IconRegistry::IconRegistry() : tick_(0) {
    for (size_t i = 0; i < MAX_CACHE; i++) {
        cache_[i].phys_size = 0;
        cache_[i].tint_argb = 0;
        cache_[i].is_color = false;
        cache_[i].occupied = false;
        cache_[i].last_use = 0;
    }
}

IconRegistry::~IconRegistry() {
    clear();
}

void IconRegistry::clear() {
    for (size_t i = 0; i < MAX_CACHE; i++) {
        cache_[i].image.reset();
        cache_[i].name.clear();
        cache_[i].is_color = false;
        cache_[i].occupied = false;
        cache_[i].last_use = 0;
    }
}

size_t IconRegistry::builtin_count() {
    return BUILTIN_COUNT;
}

const char *IconRegistry::builtin_name(size_t index) {
    return (index < BUILTIN_COUNT) ? BUILTIN_ICON_NAMES[index] : nullptr;
}

const char *IconRegistry::resolve_alias(const char *name) {
    if (!name) {
        return nullptr;
    }
    /* Backwards-compatible alias: "start" resolves to the BrisaOS logo. */
    if (strcmp(name, "start") == 0) {
        return "brisa-logo";
    }
    return name;
}

bool IconRegistry::load_png_source(const char *name, gfx::Image *out_img) {
    if (!valid_icon_name(name) || !out_img) {
        return false;
    }
    String sys_path = String::format("/usr/share/icons/%s.png", name);
    if (out_img->load_png_file(sys_path.c_str())) {
        return true;
    }
    String repo_path = String::format("share/icons/%s.png", name);
    if (out_img->load_png_file(repo_path.c_str())) {
        return true;
    }
    const char *os_dir = getenv("BRISA_OS_DIR");
    if (os_dir && os_dir[0] != '\0') {
        String env_path = String::format("%s/share/icons/%s.png", os_dir, name);
        if (out_img->load_png_file(env_path.c_str())) {
            return true;
        }
    }
    String sibling_path = String::format("../../os/share/icons/%s.png", name);
    if (out_img->load_png_file(sibling_path.c_str())) {
        return true;
    }
    return false;
}

bool IconRegistry::is_monochrome_mask(const gfx::Image &src) {
    if (!src.valid()) {
        return false;
    }
    const uint32_t *px = src.pixels();
    size_t total = static_cast<size_t>(src.width()) * static_cast<size_t>(src.height());
    bool any_visible = false;
    for (size_t i = 0; i < total; i++) {
        uint32_t p = px[i];
        if (((p >> 24) & 0xffu) == 0u) {
            continue;
        }
        any_visible = true;
        if ((p & 0x00ffffffu) != 0x00ffffffu) {
            return false;
        }
    }
    return any_visible;
}

bool IconRegistry::resample_icon(const gfx::Image &src, int32_t dst_size, bool is_mask,
                                 gfx::Color tint, gfx::Image *out_img) {
    if (!src.valid() || dst_size <= 0 || !out_img) {
        return false;
    }
    if (!out_img->allocate(dst_size, dst_size)) {
        return false;
    }

    int32_t sw = src.width();
    int32_t sh = src.height();
    const uint32_t *spx = src.pixels();
    uint32_t *dpx = out_img->pixels();
    float alpha_mul = static_cast<float>(tint.a) * (1.0f / 255.0f);

    if (sw == dst_size && sh == dst_size) {
        size_t count = static_cast<size_t>(dst_size) * static_cast<size_t>(dst_size);
        for (size_t i = 0; i < count; i++) {
            uint32_t p = spx[i];
            uint32_t a = (p >> 24) & 0xffu;
            if (a == 0u) {
                dpx[i] = 0u;
                continue;
            }
            uint8_t oa = (tint.a < 255u) ? static_cast<uint8_t>((a * tint.a + 127u) / 255u)
                                         : static_cast<uint8_t>(a);
            if (is_mask) {
                dpx[i] = gfx::Color::rgba(tint.r, tint.g, tint.b, oa).to_argb();
            } else {
                dpx[i] = (p & 0x00ffffffu) | (static_cast<uint32_t>(oa) << 24);
            }
        }
        return true;
    }

    if (sw >= dst_size && sh >= dst_size) {
        /* Exact area-averaging box filter in premultiplied alpha space for crisp downscaling. */
        float scale_x = static_cast<float>(sw) / static_cast<float>(dst_size);
        float scale_y = static_cast<float>(sh) / static_cast<float>(dst_size);

        for (int32_t dy = 0; dy < dst_size; dy++) {
            float sy0 = static_cast<float>(dy) * scale_y;
            float sy1 = static_cast<float>(dy + 1) * scale_y;
            int32_t iy0 = static_cast<int32_t>(floorf(sy0));
            int32_t iy1 = static_cast<int32_t>(ceilf(sy1));
            if (iy0 < 0) iy0 = 0;
            if (iy1 > sh) iy1 = sh;

            uint32_t *drow = dpx + static_cast<size_t>(dy) * static_cast<size_t>(dst_size);
            for (int32_t dx = 0; dx < dst_size; dx++) {
                float sx0 = static_cast<float>(dx) * scale_x;
                float sx1 = static_cast<float>(dx + 1) * scale_x;
                int32_t ix0 = static_cast<int32_t>(floorf(sx0));
                int32_t ix1 = static_cast<int32_t>(ceilf(sx1));
                if (ix0 < 0) ix0 = 0;
                if (ix1 > sw) ix1 = sw;

                float wsum = 0.0f;
                float pa = 0.0f;
                float pr = 0.0f;
                float pg = 0.0f;
                float pb = 0.0f;

                for (int32_t sy = iy0; sy < iy1; sy++) {
                    float y_top = (static_cast<float>(sy) > sy0) ? static_cast<float>(sy) : sy0;
                    float y_bot =
                        (static_cast<float>(sy + 1) < sy1) ? static_cast<float>(sy + 1) : sy1;
                    float y_ov = y_bot - y_top;
                    if (y_ov <= 0.0f) continue;

                    const uint32_t *srow = spx + static_cast<size_t>(sy) * static_cast<size_t>(sw);
                    for (int32_t sx = ix0; sx < ix1; sx++) {
                        float x_l = (static_cast<float>(sx) > sx0) ? static_cast<float>(sx) : sx0;
                        float x_r =
                            (static_cast<float>(sx + 1) < sx1) ? static_cast<float>(sx + 1) : sx1;
                        float x_ov = x_r - x_l;
                        if (x_ov <= 0.0f) continue;

                        float wt = x_ov * y_ov;
                        wsum += wt;
                        uint32_t p = srow[sx];
                        uint32_t a = (p >> 24) & 0xffu;
                        if (a == 0u) continue;
                        float af = static_cast<float>(a) * (1.0f / 255.0f);
                        float aw = wt * af;
                        pa += aw;
                        if (!is_mask) {
                            pr += static_cast<float>((p >> 16) & 0xffu) * aw;
                            pg += static_cast<float>((p >> 8) & 0xffu) * aw;
                            pb += static_cast<float>(p & 0xffu) * aw;
                        }
                    }
                }

                if (wsum <= 0.0f || pa <= 0.0001f) {
                    drow[dx] = 0u;
                    continue;
                }
                uint8_t oa = clamp_u8((pa / wsum) * 255.0f * alpha_mul);
                if (oa == 0u) {
                    drow[dx] = 0u;
                } else if (is_mask) {
                    drow[dx] = gfx::Color::rgba(tint.r, tint.g, tint.b, oa).to_argb();
                } else {
                    drow[dx] = gfx::Color::rgba(clamp_u8(pr / pa), clamp_u8(pg / pa),
                                                clamp_u8(pb / pa), oa)
                                   .to_argb();
                }
            }
        }
        return true;
    }

    /* Smooth bilinear upscaling in premultiplied alpha space when target exceeds source size. */
    float scale_x = static_cast<float>(sw) / static_cast<float>(dst_size);
    float scale_y = static_cast<float>(sh) / static_cast<float>(dst_size);
    for (int32_t dy = 0; dy < dst_size; dy++) {
        float sy = (static_cast<float>(dy) + 0.5f) * scale_y - 0.5f;
        if (sy < 0.0f) sy = 0.0f;
        if (sy > static_cast<float>(sh - 1)) sy = static_cast<float>(sh - 1);
        int32_t y0 = static_cast<int32_t>(floorf(sy));
        int32_t y1 = (y0 + 1 < sh) ? (y0 + 1) : y0;
        float fy = sy - static_cast<float>(y0);

        uint32_t *drow = dpx + static_cast<size_t>(dy) * static_cast<size_t>(dst_size);
        for (int32_t dx = 0; dx < dst_size; dx++) {
            float sx = (static_cast<float>(dx) + 0.5f) * scale_x - 0.5f;
            if (sx < 0.0f) sx = 0.0f;
            if (sx > static_cast<float>(sw - 1)) sx = static_cast<float>(sw - 1);
            int32_t x0 = static_cast<int32_t>(floorf(sx));
            int32_t x1 = (x0 + 1 < sw) ? (x0 + 1) : x0;
            float fx = sx - static_cast<float>(x0);

            float wts[4] = {(1.0f - fx) * (1.0f - fy), fx * (1.0f - fy),
                            (1.0f - fx) * fy, fx * fy};
            uint32_t cs[4] = {
                spx[static_cast<size_t>(y0) * static_cast<size_t>(sw) + static_cast<size_t>(x0)],
                spx[static_cast<size_t>(y0) * static_cast<size_t>(sw) + static_cast<size_t>(x1)],
                spx[static_cast<size_t>(y1) * static_cast<size_t>(sw) + static_cast<size_t>(x0)],
                spx[static_cast<size_t>(y1) * static_cast<size_t>(sw) + static_cast<size_t>(x1)],
            };
            float pa = 0.0f, pr = 0.0f, pg = 0.0f, pb = 0.0f;
            for (int k = 0; k < 4; k++) {
                float af = static_cast<float>((cs[k] >> 24) & 0xffu) * (1.0f / 255.0f);
                float aw = af * wts[k];
                pa += aw;
                if (!is_mask) {
                    pr += static_cast<float>((cs[k] >> 16) & 0xffu) * aw;
                    pg += static_cast<float>((cs[k] >> 8) & 0xffu) * aw;
                    pb += static_cast<float>(cs[k] & 0xffu) * aw;
                }
            }
            if (pa <= 0.0001f) {
                drow[dx] = 0u;
                continue;
            }
            uint8_t oa = clamp_u8(pa * 255.0f * alpha_mul);
            if (oa == 0u) {
                drow[dx] = 0u;
            } else if (is_mask) {
                drow[dx] = gfx::Color::rgba(tint.r, tint.g, tint.b, oa).to_argb();
            } else {
                drow[dx] = gfx::Color::rgba(clamp_u8(pr / pa), clamp_u8(pg / pa),
                                            clamp_u8(pb / pa), oa)
                               .to_argb();
            }
        }
    }
    return true;
}

bool IconRegistry::is_color_icon(const char *name) {
    const char *resolved = resolve_alias(name);
    if (!valid_icon_name(resolved)) {
        return false;
    }
    for (size_t i = 0; i < MAX_CACHE; i++) {
        if (cache_[i].occupied && cache_[i].name == resolved) {
            return cache_[i].is_color;
        }
    }
    gfx::Image src;
    if (!load_png_source(resolved, &src)) {
        return false;
    }
    return !is_monochrome_mask(src);
}

const gfx::Image *IconRegistry::get(const char *name, int32_t phys_size, gfx::Color tint) {
    const char *resolved = resolve_alias(name);
    if (!valid_icon_name(resolved) || phys_size <= 0) {
        return nullptr;
    }
    uint32_t tint_key = tint.to_argb();
    uint32_t alpha_key = static_cast<uint32_t>(tint.a) << 24;
    tick_++;

    size_t lru_idx = 0;
    uint64_t lru_tick = static_cast<uint64_t>(-1);
    for (size_t i = 0; i < MAX_CACHE; i++) {
        if (cache_[i].occupied && cache_[i].phys_size == phys_size &&
            cache_[i].name == resolved) {
            bool key_match = cache_[i].is_color ? (cache_[i].tint_argb == alpha_key)
                                                : (cache_[i].tint_argb == tint_key);
            if (key_match) {
                cache_[i].last_use = tick_;
                return &cache_[i].image;
            }
        }
        if (!cache_[i].occupied) {
            lru_idx = i;
            lru_tick = 0;
        } else if (cache_[i].last_use < lru_tick) {
            lru_tick = cache_[i].last_use;
            lru_idx = i;
        }
    }

    gfx::Image src;
    if (!load_png_source(resolved, &src)) {
        return nullptr;
    }
    bool is_mask = is_monochrome_mask(src);

    gfx::Image img;
    if (!resample_icon(src, phys_size, is_mask, tint, &img)) {
        return nullptr;
    }

    CacheSlot &dst = cache_[lru_idx];
    dst.name = resolved;
    dst.phys_size = phys_size;
    dst.is_color = !is_mask;
    dst.tint_argb = dst.is_color ? alpha_key : tint_key;
    dst.occupied = true;
    dst.last_use = tick_;
    dst.image = ui::move(img);
    return &dst.image;
}

bool IconRegistry::draw(PaintContext &ctx, const char *name, int32_t x, int32_t y,
                        int32_t logical_size, gfx::Color tint) {
    int32_t phys_sz = ctx.to_phys(logical_size);
    if (phys_sz < 1) phys_sz = 1;
    const gfx::Image *img = get(name, phys_sz, tint);
    if (!img || !img->valid()) {
        return false;
    }
    ctx.blit_image(x, y, *img);
    return true;
}

IconRegistry &icons() {
    if (!g_icon_registry) {
        g_icon_registry = new IconRegistry();
    }
    return *g_icon_registry;
}

} // namespace ui
