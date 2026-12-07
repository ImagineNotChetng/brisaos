#ifndef WINLINUX_UI_EVENT_HPP
#define WINLINUX_UI_EVENT_HPP

#include <stdint.h>

namespace ui {

constexpr uint32_t MOD_NONE = 0u;
constexpr uint32_t MOD_SHIFT = 1u << 0;
constexpr uint32_t MOD_CTRL = 1u << 1;
constexpr uint32_t MOD_ALT = 1u << 2;
constexpr uint32_t MOD_SUPER = 1u << 3;
constexpr uint32_t MOD_CAPS = 1u << 4;

enum class MouseButton : uint8_t {
    None = 0,
    Left = 1,
    Right = 2,
    Middle = 3,
};

enum class PointerEventKind : uint8_t {
    Enter = 0,
    Leave = 1,
    Motion = 2,
    Down = 3,
    Up = 4,
};

struct PointerEvent {
    PointerEventKind kind = PointerEventKind::Motion;
    int32_t x = 0;
    int32_t y = 0;
    MouseButton button = MouseButton::None;
    uint32_t modifiers = MOD_NONE;
    uint32_t serial = 0;
    uint32_t time_ms = 0;
    uint8_t click_count = 1;
};

struct WheelEvent {
    int32_t x = 0;
    int32_t y = 0;
    int32_t dx = 0;
    int32_t dy = 0;
    uint32_t modifiers = MOD_NONE;
    uint32_t time_ms = 0;
};

enum class KeyEventKind : uint8_t {
    Down = 0,
    Up = 1,
};

struct KeyEvent {
    KeyEventKind kind = KeyEventKind::Down;
    uint32_t keycode = 0; /* Linux evdev keycode (KEY_*) */
    uint32_t keysym = 0;  /* XKB keysym (XKB_KEY_*) */
    uint32_t modifiers = MOD_NONE;
    char utf8[16] = {};
    uint8_t utf8_len = 0;
    bool repeat = false;
    uint32_t serial = 0;
    uint32_t time_ms = 0;
};

struct ResizeEvent {
    int32_t width = 0;
    int32_t height = 0;
    uint32_t scale_120 = 120u;
};

} // namespace ui

#endif
