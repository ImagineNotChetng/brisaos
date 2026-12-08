#include "icons.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace ui {

namespace {

IconRegistry *g_icon_registry = nullptr;

struct BuiltinIcon {
    const char *name;
    const char *body;
};

/* Original WinLinux geometric Fluent-style 20x20 icons (MIT license, 1.5px rounded stroke). */
constexpr BuiltinIcon BUILTIN_ICONS[] = {
    {"home",
     "<path d='M3 9.5L10 3.5L17 9.5V16.5C17 17.05 16.55 17.5 16 17.5H12.5V12.5H7.5V17.5H4C3.45 17.5 3 17.05 3 16.5V9.5Z'/>"},
    {"settings",
     "<circle cx='10' cy='10' r='3'/><path d='M10 2.5V4.5M10 15.5V17.5M2.5 10H4.5M15.5 10H17.5M4.7 4.7L6.1 6.1M13.9 13.9L15.3 15.3M15.3 4.7L13.9 6.1M6.1 13.9L4.7 15.3'/>"},
    {"search", "<circle cx='9' cy='9' r='5.5'/><path d='M13.2 13.2L17 17'/>"},
    {"folder",
     "<path d='M2.5 5.5C2.5 4.67 3.17 4 4 4H8L9.6 5.8H16C16.83 5.8 17.5 6.47 17.5 7.3V15C17.5 15.83 16.83 16.5 16 16.5H4C3.17 16.5 2.5 15.83 2.5 15V5.5Z'/>"},
    {"file",
     "<path d='M4.5 3.5C4.5 2.95 4.95 2.5 5.5 2.5H11.5L15.5 6.5V16.5C15.5 17.05 15.05 17.5 14.5 17.5H5.5C4.95 17.5 4.5 17.05 4.5 16.5V3.5Z'/><path d='M11.5 2.5V6.5H15.5'/>"},
    {"check", "<path d='M4 10.5L8.2 14.7L16 5.5'/>"},
    {"close", "<path d='M5 5L15 15M15 5L5 15'/>"},
    {"plus", "<path d='M10 4V16M4 10H16'/>"},
    {"minus", "<path d='M4 10H16'/>"},
    {"chevron-down", "<path d='M5 7.5L10 12.5L15 7.5'/>"},
    {"chevron-right", "<path d='M7.5 5L12.5 10L7.5 15'/>"},
    {"copy",
     "<rect x='7' y='7' width='9.5' height='10.5' rx='1.5'/><path d='M13 7V4.5C13 3.67 12.33 3 11.5 3H5C4.17 3 3.5 3.67 3.5 4.5V12.5C3.5 13.33 4.17 14 5 14H7'/>"},
    {"cut",
     "<circle cx='6' cy='14.5' r='2.2'/><circle cx='14' cy='14.5' r='2.2'/><path d='M7.5 12.8L14.5 4M12.5 12.8L5.5 4'/>"},
    {"paste",
     "<rect x='4' y='4.5' width='12' height='13' rx='1.5'/><path d='M7.5 4.5V3.5C7.5 2.95 7.95 2.5 8.5 2.5H11.5C12.05 2.5 12.5 2.95 12.5 3.5V4.5'/>"},
    {"undo", "<path d='M7 5L3.5 8.5L7 12'/><path d='M3.5 8.5H12C14.5 8.5 16.5 10.5 16.5 13C16.5 15 15 16.5 13 16.5H9'/>"},
    {"redo", "<path d='M13 5L16.5 8.5L13 12'/><path d='M16.5 8.5H8C5.5 8.5 3.5 10.5 3.5 13C3.5 15 5 16.5 7 16.5H11'/>"},
    {"sun",
     "<circle cx='10' cy='10' r='3.5'/><path d='M10 2.5V4.2M10 15.8V17.5M2.5 10H4.2M15.8 10H17.5M4.7 4.7L5.9 5.9M14.1 14.1L15.3 15.3M15.3 4.7L14.1 5.9M5.9 14.1L4.7 15.3'/>"},
    {"moon", "<path d='M15.5 12.6A6.5 6.5 0 0 1 7.4 4.5A6.5 6.5 0 1 0 15.5 12.6Z'/>"},
    {"info", "<circle cx='10' cy='10' r='7'/><path d='M10 9V14M10 6.5V6.6'/>"},
    {"warning", "<path d='M10 3.2L17.2 16H2.8L10 3.2Z'/><path d='M10 8V11.5M10 13.8V14'/>"},
    {"globe",
     "<circle cx='10' cy='10' r='7'/><ellipse cx='10' cy='10' rx='3.2' ry='7'/><path d='M3.3 10H16.7M4.5 6.5H15.5M4.5 13.5H15.5'/>"},
    {"accessibility",
     "<circle cx='10' cy='4.5' r='1.7'/><path d='M4 8.2H16M10 8.2V12.5M10 12.5L7 17M10 12.5L13 17'/>"},
    {"menu", "<path d='M3.5 5.5H16.5M3.5 10H16.5M3.5 14.5H16.5'/>"},
    {"star",
     "<path d='M10 3L12.1 7.3L16.8 8L13.4 11.3L14.2 16L10 13.8L5.8 16L6.6 11.3L3.2 8L7.9 7.3L10 3Z'/>"},
    {"start",
     "<rect x='3' y='3' width='5.8' height='5.8' rx='1.2'/><rect x='11.2' y='3' width='5.8' height='5.8' rx='1.2'/><rect x='3' y='11.2' width='5.8' height='5.8' rx='1.2'/><rect x='11.2' y='11.2' width='5.8' height='5.8' rx='1.2'/>"},
    {"terminal",
     "<rect x='2.5' y='3.5' width='15' height='13' rx='2'/><path d='M6 8L9 10.5L6 13M10.5 13H14'/>"},
    {"apps",
     "<circle cx='5.5' cy='5.5' r='1.3'/><circle cx='10' cy='5.5' r='1.3'/><circle cx='14.5' cy='5.5' r='1.3'/><circle cx='5.5' cy='10' r='1.3'/><circle cx='10' cy='10' r='1.3'/><circle cx='14.5' cy='10' r='1.3'/><circle cx='5.5' cy='14.5' r='1.3'/><circle cx='10' cy='14.5' r='1.3'/><circle cx='14.5' cy='14.5' r='1.3'/>"},
    {"volume",
     "<path d='M3 8H6L10.5 4.5V15.5L6 12H3V8Z'/><path d='M13.5 7.2C14.7 8.4 14.7 11.6 13.5 12.8M15.8 5.2C18 7.5 18 12.5 15.8 14.8'/>"},
    {"volume-mute",
     "<path d='M3 8H6L10.5 4.5V15.5L6 12H3V8Z'/><path d='M13.5 7.5L17.5 12.5M17.5 7.5L13.5 12.5'/>"},
    {"network",
     "<path d='M3.2 8.2C7 4.8 13 4.8 16.8 8.2M5.6 11C8.1 8.8 11.9 8.8 14.4 11M8.2 13.7C9.2 12.8 10.8 12.8 11.8 13.7'/><circle cx='10' cy='16' r='1.1'/>"},
    {"battery",
     "<rect x='2.5' y='6' width='13.5' height='8' rx='1.5'/><path d='M17.5 8.5V11.5M5 8.5V11.5M8 8.5V11.5M11 8.5V11.5'/>"},
    {"bell",
     "<path d='M5 13.5V9.5C5 6.7 7.2 4.5 10 4.5C12.8 4.5 15 6.7 15 9.5V13.5L16.8 15.2H3.2L5 13.5Z'/><path d='M8.5 16.8C9.2 17.6 10.8 17.6 11.5 16.8'/>"},
    {"power",
     "<path d='M10 3V9.5M6.2 5.4A6.5 6.5 0 1 0 13.8 5.4'/>"},
    {"lock",
     "<rect x='4.5' y='9' width='11' height='8' rx='1.8'/><path d='M6.8 9V6.5C6.8 4.7 8.2 3.3 10 3.3C11.8 3.3 13.2 4.7 13.2 6.5V9'/>"},
    {"desktop",
     "<rect x='2.5' y='3.5' width='15' height='10.5' rx='1.5'/><path d='M7 16.5H13M10 14V16.5'/>"},
    {"user",
     "<circle cx='10' cy='6.8' r='3.2'/><path d='M4 16.5C4.5 13.2 7 11.8 10 11.8C13 11.8 15.5 13.2 16 16.5'/>"},
};

constexpr size_t BUILTIN_COUNT = sizeof(BUILTIN_ICONS) / sizeof(BUILTIN_ICONS[0]);

bool read_small_file(const char *path, String *out) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    char buf[16384];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    if (n == 0) {
        return false;
    }
    buf[n] = '\0';
    return out->assign(buf, n);
}

} // namespace

IconRegistry::IconRegistry() : tick_(0) {
    for (size_t i = 0; i < MAX_CACHE; i++) {
        cache_[i].phys_size = 0;
        cache_[i].tint_argb = 0;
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
        cache_[i].occupied = false;
        cache_[i].last_use = 0;
    }
}

size_t IconRegistry::builtin_count() {
    return BUILTIN_COUNT;
}

const char *IconRegistry::builtin_name(size_t index) {
    return (index < BUILTIN_COUNT) ? BUILTIN_ICONS[index].name : nullptr;
}

bool IconRegistry::load_svg_source(const char *name, String *out_svg) const {
    if (!name || *name == '\0' || !out_svg) {
        return false;
    }
    /* Reject path traversal characters in icon names. */
    if (strchr(name, '/') || strchr(name, '\\') || strstr(name, "..")) {
        return false;
    }

    String sys_path = String::format("/usr/share/icons/%s.svg", name);
    if (read_small_file(sys_path.c_str(), out_svg)) {
        return true;
    }
    String repo_path = String::format("share/icons/%s.svg", name);
    if (read_small_file(repo_path.c_str(), out_svg)) {
        return true;
    }

    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        if (strcmp(BUILTIN_ICONS[i].name, name) == 0) {
            *out_svg = String::format(
                "<svg xmlns='http://www.w3.org/2000/svg' width='20' height='20' viewBox='0 0 20 20' "
                "fill='none' stroke='currentColor' stroke-width='1.5' stroke-linecap='round' "
                "stroke-linejoin='round'>%s</svg>",
                BUILTIN_ICONS[i].body);
            return true;
        }
    }
    return false;
}

String IconRegistry::apply_tint(const String &svg, gfx::Color tint) {
    char hex[10];
    snprintf(hex, sizeof(hex), "#%02x%02x%02x", tint.r, tint.g, tint.b);
    String out;
    out.reserve(svg.size() + 16);
    size_t pos = 0;
    const char *needle = "currentColor";
    size_t nlen = strlen(needle);
    while (pos < svg.size()) {
        size_t hit = svg.find(needle, pos);
        if (hit == String::NPOS) {
            out.append(svg.c_str() + pos, svg.size() - pos);
            break;
        }
        out.append(svg.c_str() + pos, hit - pos);
        out.append(hex);
        pos = hit + nlen;
    }
    return out;
}

const gfx::Image *IconRegistry::get(const char *name, int32_t phys_size, gfx::Color tint) {
    if (!name || *name == '\0' || phys_size <= 0) {
        return nullptr;
    }
    uint32_t tint_key = tint.to_argb();
    tick_++;

    size_t lru_idx = 0;
    uint64_t lru_tick = static_cast<uint64_t>(-1);
    for (size_t i = 0; i < MAX_CACHE; i++) {
        if (cache_[i].occupied && cache_[i].phys_size == phys_size &&
            cache_[i].tint_argb == tint_key && cache_[i].name == name) {
            cache_[i].last_use = tick_;
            return &cache_[i].image;
        }
        if (!cache_[i].occupied) {
            lru_idx = i;
            lru_tick = 0;
        } else if (cache_[i].last_use < lru_tick) {
            lru_tick = cache_[i].last_use;
            lru_idx = i;
        }
    }

    String raw_svg;
    if (!load_svg_source(name, &raw_svg)) {
        return nullptr;
    }
    String tinted = apply_tint(raw_svg, tint);

    gfx::Image img;
    if (!img.load_svg_memory(tinted.c_str(), tinted.size(), phys_size, phys_size)) {
        return nullptr;
    }
    /* Apply tint alpha if translucent. */
    if (tint.a < 255u && img.valid()) {
        uint32_t *px = img.pixels();
        size_t count = static_cast<size_t>(img.width()) * static_cast<size_t>(img.height());
        for (size_t i = 0; i < count; i++) {
            uint32_t a = (((px[i] >> 24) & 0xffu) * tint.a + 127u) / 255u;
            px[i] = (px[i] & 0x00ffffffu) | (a << 24);
        }
    }

    CacheSlot &dst = cache_[lru_idx];
    dst.name = name;
    dst.phys_size = phys_size;
    dst.tint_argb = tint_key;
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
