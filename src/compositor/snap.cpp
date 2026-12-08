#include "snap.hpp"

namespace comp {

SnapZone snap_zone_from_u32(uint32_t raw) {
    if (raw <= static_cast<uint32_t>(SnapZone::RightThird)) {
        return static_cast<SnapZone>(raw);
    }
    return SnapZone::None;
}

gfx::Rect compute_snap_frame_rect(SnapZone zone, gfx::Rect wa) {
    if (wa.empty() || zone == SnapZone::None) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int32_t half_w = wa.w / 2;
    int32_t rem_w = wa.w - half_w;
    int32_t half_h = wa.h / 2;
    int32_t rem_h = wa.h - half_h;
    int32_t third_w = wa.w / 3;
    int32_t two_thirds_w = (wa.w * 2) / 3;

    switch (zone) {
    case SnapZone::LeftHalf:
        return gfx::Rect{wa.x, wa.y, half_w, wa.h};
    case SnapZone::RightHalf:
        return gfx::Rect{wa.x + half_w, wa.y, rem_w, wa.h};
    case SnapZone::TopLeft:
        return gfx::Rect{wa.x, wa.y, half_w, half_h};
    case SnapZone::TopRight:
        return gfx::Rect{wa.x + half_w, wa.y, rem_w, half_h};
    case SnapZone::BottomLeft:
        return gfx::Rect{wa.x, wa.y + half_h, half_w, rem_h};
    case SnapZone::BottomRight:
        return gfx::Rect{wa.x + half_w, wa.y + half_h, rem_w, rem_h};
    case SnapZone::Maximize:
        return wa;
    case SnapZone::LeftTwoThirds:
        return gfx::Rect{wa.x, wa.y, two_thirds_w, wa.h};
    case SnapZone::RightOneThird:
        return gfx::Rect{wa.x + two_thirds_w, wa.y, wa.w - two_thirds_w, wa.h};
    case SnapZone::LeftThird:
        return gfx::Rect{wa.x, wa.y, third_w, wa.h};
    case SnapZone::CenterThird:
        return gfx::Rect{wa.x + third_w, wa.y, third_w, wa.h};
    case SnapZone::RightThird:
        return gfx::Rect{wa.x + two_thirds_w, wa.y, wa.w - two_thirds_w, wa.h};
    case SnapZone::None:
    default:
        return gfx::Rect{0, 0, 0, 0};
    }
}

SnapZone detect_drag_snap_zone(int32_t ptr_x, int32_t ptr_y, gfx::Rect wa) {
    if (wa.empty()) {
        return SnapZone::None;
    }
    bool near_left = ptr_x <= wa.x + SNAP_EDGE_THRESHOLD;
    bool near_right = ptr_x >= wa.right() - 1 - SNAP_EDGE_THRESHOLD;
    bool near_top = ptr_y <= wa.y + SNAP_EDGE_THRESHOLD;
    bool in_top_corner = ptr_y <= wa.y + SNAP_CORNER_THRESHOLD;
    bool in_bottom_corner = ptr_y >= wa.bottom() - 1 - SNAP_CORNER_THRESHOLD;

    if (near_left) {
        if (in_top_corner) return SnapZone::TopLeft;
        if (in_bottom_corner) return SnapZone::BottomLeft;
        return SnapZone::LeftHalf;
    }
    if (near_right) {
        if (in_top_corner) return SnapZone::TopRight;
        if (in_bottom_corner) return SnapZone::BottomRight;
        return SnapZone::RightHalf;
    }
    if (near_top) {
        return SnapZone::Maximize;
    }
    return SnapZone::None;
}

} // namespace comp
