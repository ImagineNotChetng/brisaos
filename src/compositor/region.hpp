#ifndef WINLINUX_COMPOSITOR_REGION_HPP
#define WINLINUX_COMPOSITOR_REGION_HPP

#include "canvas.hpp"

#include <stddef.h>
#include <stdint.h>

namespace comp {

/* Bounded set of disjoint 2D rectangles used for damage tracking, opaque culling, and input. */
class Region {
  public:
    static constexpr size_t MAX_RECTS = 64;

    Region() : count_(0) {}
    explicit Region(const gfx::Rect &r) : count_(0) { add(r); }

    void clear() { count_ = 0; }
    bool empty() const { return count_ == 0; }
    size_t count() const { return count_; }
    const gfx::Rect *rects() const { return rects_; }

    /* Clamps an arbitrary 64-bit box to safe coordinate bounds to avoid 32-bit overflow. */
    static gfx::Rect clamp_safe(int64_t x0, int64_t y0, int64_t x1, int64_t y1);

    /* Adds rectangle r while keeping stored rectangles pairwise disjoint. */
    void add(const gfx::Rect &r);
    void add_box(int64_t x0, int64_t y0, int64_t x1, int64_t y1);

    /* Subtracts rectangle sub. If conservative_overflow is true (for damage regions), any
     * overflow falls back to keeping the bounding box rather than dropping covered pixels.
     */
    void subtract(const gfx::Rect &sub, bool conservative_overflow = true);

    void union_with(const Region &other);
    void subtract_region(const Region &other, bool conservative_overflow = true);
    void intersect_rect(const gfx::Rect &clip);
    void translate(int32_t dx, int32_t dy);

    gfx::Rect extents() const;
    uint64_t area() const;
    bool contains(int32_t x, int32_t y) const;
    bool equals(const Region &other) const;

  private:
    void collapse_to_extents();

    gfx::Rect rects_[MAX_RECTS];
    size_t count_;
};

} // namespace comp

#endif
