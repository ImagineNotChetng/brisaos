#ifndef WINLINUX_COMPOSITOR_SNAP_HPP
#define WINLINUX_COMPOSITOR_SNAP_HPP

#include "canvas.hpp"

#include <stdint.h>

namespace comp {

/* Wire-compatible with zwinlinux_shell_v1_snap_zone. */
enum class SnapZone : uint32_t {
    None = 0,
    LeftHalf = 1,
    RightHalf = 2,
    TopLeft = 3,
    TopRight = 4,
    BottomLeft = 5,
    BottomRight = 6,
    Maximize = 7,
    LeftTwoThirds = 8,
    RightOneThird = 9,
    LeftThird = 10,
    CenterThird = 11,
    RightThird = 12,
};

constexpr int32_t SNAP_EDGE_THRESHOLD = 12;
constexpr int32_t SNAP_CORNER_THRESHOLD = 64;

/* Returns the outer window frame rect (including SSD titlebar) for a snap zone inside work_area. */
gfx::Rect compute_snap_frame_rect(SnapZone zone, gfx::Rect work_area);

/* Detects the active drag-to-edge/corner snap zone for pointer (ptr_x, ptr_y) in work_area. */
SnapZone detect_drag_snap_zone(int32_t ptr_x, int32_t ptr_y, gfx::Rect work_area);

/* Validates a wire uint32_t into SnapZone (returns SnapZone::None if out of range). */
SnapZone snap_zone_from_u32(uint32_t raw);

} // namespace comp

#endif
