#include "font_manager.hpp"

#include <string.h>
#include <unistd.h>

namespace ui {

namespace {

FontManager *g_font_manager = nullptr;

bool file_readable(const char *path) {
    return path && access(path, R_OK) == 0;
}

} // namespace

FontManager::FontManager() : use_tick_(0), text_scale_(1.0f) {
    for (size_t i = 0; i < MAX_SLOTS; i++) {
        slots_[i].role = FontRole::Regular;
        slots_[i].phys_px = 0;
        slots_[i].loaded = false;
        slots_[i].last_use = 0;
    }
}

FontManager::~FontManager() {
    clear();
}

void FontManager::clear() {
    for (size_t i = 0; i < MAX_SLOTS; i++) {
        slots_[i].font.reset();
        slots_[i].loaded = false;
        slots_[i].phys_px = 0;
        slots_[i].last_use = 0;
    }
}

void FontManager::set_text_scale(float scale) {
    text_scale_ = ui::clamp(scale, 0.75f, 2.5f);
}

uint32_t FontManager::style_logical_px(TextStyle style) const {
    switch (style) {
    case TextStyle::Caption:
        return 12u;
    case TextStyle::Body:
        return 14u;
    case TextStyle::Subtitle:
        return 18u;
    case TextStyle::Title:
        return 24u;
    default:
        return 14u;
    }
}

FontRole FontManager::style_role(TextStyle style) const {
    switch (style) {
    case TextStyle::Subtitle:
    case TextStyle::Title:
        return FontRole::SemiBold;
    default:
        return FontRole::Regular;
    }
}

const char *FontManager::resolve_path(FontRole role) const {
    if (role == FontRole::SemiBold) {
        if (file_readable(gfx::DEFAULT_UI_FONT_SEMIBOLD)) return gfx::DEFAULT_UI_FONT_SEMIBOLD;
        if (file_readable("build/fonts/Inter-SemiBold.ttf")) return "build/fonts/Inter-SemiBold.ttf";
    } else if (role == FontRole::Mono) {
        if (file_readable(gfx::DEFAULT_MONO_FONT)) return gfx::DEFAULT_MONO_FONT;
        if (file_readable("build/fonts/CascadiaMono.ttf")) return "build/fonts/CascadiaMono.ttf";
    }
    if (file_readable(gfx::DEFAULT_UI_FONT_REGULAR)) return gfx::DEFAULT_UI_FONT_REGULAR;
    if (file_readable("build/fonts/Inter-Regular.ttf")) return "build/fonts/Inter-Regular.ttf";
    return nullptr;
}

const gfx::Font *FontManager::get(FontRole role, uint32_t logical_px, uint32_t scale_120) {
    if (logical_px == 0) {
        logical_px = 14u;
    }
    if (scale_120 == 0) {
        scale_120 = 120u;
    }
    float scaled = static_cast<float>(logical_px) * text_scale_ *
                   (static_cast<float>(scale_120) / 120.0f);
    uint32_t phys_px = static_cast<uint32_t>(scaled + 0.5f);
    if (phys_px < 6u) phys_px = 6u;
    if (phys_px > 160u) phys_px = 160u;

    use_tick_++;
    size_t lru_idx = 0;
    uint64_t lru_tick = static_cast<uint64_t>(-1);
    for (size_t i = 0; i < MAX_SLOTS; i++) {
        if (slots_[i].loaded && slots_[i].role == role && slots_[i].phys_px == phys_px) {
            slots_[i].last_use = use_tick_;
            return &slots_[i].font;
        }
        if (!slots_[i].loaded) {
            lru_idx = i;
            lru_tick = 0;
        } else if (slots_[i].last_use < lru_tick) {
            lru_tick = slots_[i].last_use;
            lru_idx = i;
        }
    }

    const char *path = resolve_path(role);
    if (!path) {
        return nullptr;
    }
    Slot &dst = slots_[lru_idx];
    dst.font.reset();
    if (!dst.font.load_file(path, phys_px)) {
        dst.loaded = false;
        return nullptr;
    }
    dst.role = role;
    dst.phys_px = phys_px;
    dst.loaded = true;
    dst.last_use = use_tick_;
    return &dst.font;
}

const gfx::Font *FontManager::get_style(TextStyle style, uint32_t scale_120) {
    return get(style_role(style), style_logical_px(style), scale_120);
}

gfx::TextMetrics FontManager::measure(FontRole role, uint32_t logical_px, const char *utf8,
                                      size_t len, const gfx::TextOptions &opts) {
    const gfx::Font *f = get(role, logical_px, 120u);
    if (!f || !f->valid()) {
        int32_t h = static_cast<int32_t>(static_cast<float>(logical_px) * text_scale_ * 1.3f + 0.5f);
        int32_t w = static_cast<int32_t>(len) * ui::max(6, h / 2);
        return gfx::TextMetrics{w, h, len > 0 ? 1 : 0};
    }
    return f->measure_text(utf8, len, opts);
}

gfx::TextMetrics FontManager::measure_style(TextStyle style, const char *utf8,
                                            const gfx::TextOptions &opts) {
    if (!utf8) {
        return gfx::TextMetrics{0, 0, 0};
    }
    return measure(style_role(style), style_logical_px(style), utf8, strlen(utf8), opts);
}

FontManager &fonts() {
    if (!g_font_manager) {
        g_font_manager = new FontManager();
    }
    return *g_font_manager;
}

} // namespace ui
