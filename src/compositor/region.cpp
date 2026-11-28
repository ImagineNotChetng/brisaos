#include "region.hpp"

namespace comp {

namespace {

constexpr int64_t COORD_MIN = -(1ll << 29);
constexpr int64_t COORD_MAX = (1ll << 29);

int64_t clamp_coord(int64_t v) {
    if (v < COORD_MIN) {
        return COORD_MIN;
    }
    if (v > COORD_MAX) {
        return COORD_MAX;
    }
    return v;
}

bool rect_contains_rect(const gfx::Rect &outer, const gfx::Rect &inner) {
    return outer.x <= inner.x && outer.y <= inner.y && outer.right() >= inner.right() &&
           outer.bottom() >= inner.bottom();
}

bool rect_equal(const gfx::Rect &a, const gfx::Rect &b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

/* Splits r \ sub into 0..4 pairwise-disjoint rectangles written to out[]. */
size_t split_rect_minus(const gfx::Rect &r, const gfx::Rect &sub, gfx::Rect out[4]) {
    gfx::Rect inter = r.intersect(sub);
    if (inter.empty()) {
        out[0] = r;
        return 1;
    }
    size_t n = 0;
    if (inter.y > r.y) {
        out[n++] = gfx::Rect{r.x, r.y, r.w, inter.y - r.y};
    }
    if (inter.bottom() < r.bottom()) {
        out[n++] = gfx::Rect{r.x, static_cast<int32_t>(inter.bottom()), r.w,
                             static_cast<int32_t>(r.bottom() - inter.bottom())};
    }
    if (inter.x > r.x) {
        out[n++] = gfx::Rect{r.x, inter.y, inter.x - r.x, inter.h};
    }
    if (inter.right() < r.right()) {
        out[n++] = gfx::Rect{static_cast<int32_t>(inter.right()), inter.y,
                             static_cast<int32_t>(r.right() - inter.right()), inter.h};
    }
    return n;
}

} // namespace

gfx::Rect Region::clamp_safe(int64_t x0, int64_t y0, int64_t x1, int64_t y1) {
    x0 = clamp_coord(x0);
    y0 = clamp_coord(y0);
    x1 = clamp_coord(x1);
    y1 = clamp_coord(y1);
    if (x1 <= x0 || y1 <= y0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    return gfx::Rect{
        static_cast<int32_t>(x0),
        static_cast<int32_t>(y0),
        static_cast<int32_t>(x1 - x0),
        static_cast<int32_t>(y1 - y0),
    };
}

void Region::collapse_to_extents() {
    if (count_ <= 1) {
        return;
    }
    gfx::Rect ext = extents();
    count_ = 0;
    if (!ext.empty()) {
        rects_[0] = ext;
        count_ = 1;
    }
}

void Region::add_box(int64_t x0, int64_t y0, int64_t x1, int64_t y1) {
    add(clamp_safe(x0, y0, x1, y1));
}

void Region::add(const gfx::Rect &raw) {
    if (raw.empty()) {
        return;
    }
    gfx::Rect r = clamp_safe(raw.x, raw.y, raw.right(), raw.bottom());
    if (r.empty()) {
        return;
    }

    /* Fast path: already covered by an existing rectangle, or drop rectangles covered by r. */
    size_t write = 0;
    for (size_t i = 0; i < count_; i++) {
        if (rect_contains_rect(rects_[i], r)) {
            return;
        }
        if (!rect_contains_rect(r, rects_[i])) {
            rects_[write++] = rects_[i];
        }
    }
    count_ = write;

    /* Subtract every existing rectangle from r so newly added pieces stay disjoint. */
    Region extra;
    extra.rects_[0] = r;
    extra.count_ = 1;
    for (size_t i = 0; i < count_ && !extra.empty(); i++) {
        extra.subtract(rects_[i], true);
    }
    if (extra.empty()) {
        return;
    }

    /* Simple coalescing: merge when a single extra rect shares an exact edge with an existing one. */
    if (extra.count_ == 1) {
        const gfx::Rect &e = extra.rects_[0];
        for (size_t i = 0; i < count_; i++) {
            gfx::Rect &cur = rects_[i];
            if (cur.y == e.y && cur.h == e.h && (cur.right() == e.x || e.right() == cur.x)) {
                int64_t nx0 = cur.x < e.x ? cur.x : e.x;
                int64_t nx1 = cur.right() > e.right() ? cur.right() : e.right();
                cur = clamp_safe(nx0, cur.y, nx1, cur.bottom());
                return;
            }
            if (cur.x == e.x && cur.w == e.w && (cur.bottom() == e.y || e.bottom() == cur.y)) {
                int64_t ny0 = cur.y < e.y ? cur.y : e.y;
                int64_t ny1 = cur.bottom() > e.bottom() ? cur.bottom() : e.bottom();
                cur = clamp_safe(cur.x, ny0, cur.right(), ny1);
                return;
            }
        }
    }

    if (count_ + extra.count_ > MAX_RECTS) {
        gfx::Rect ext = extents();
        int64_t x0 = ext.empty() ? r.x : (ext.x < r.x ? ext.x : r.x);
        int64_t y0 = ext.empty() ? r.y : (ext.y < r.y ? ext.y : r.y);
        int64_t x1 = ext.empty() ? r.right() : (ext.right() > r.right() ? ext.right() : r.right());
        int64_t y1 =
            ext.empty() ? r.bottom() : (ext.bottom() > r.bottom() ? ext.bottom() : r.bottom());
        rects_[0] = clamp_safe(x0, y0, x1, y1);
        count_ = rects_[0].empty() ? 0 : 1;
        return;
    }

    for (size_t i = 0; i < extra.count_; i++) {
        rects_[count_++] = extra.rects_[i];
    }
}

void Region::subtract(const gfx::Rect &raw_sub, bool conservative_overflow) {
    if (count_ == 0 || raw_sub.empty()) {
        return;
    }
    gfx::Rect sub = clamp_safe(raw_sub.x, raw_sub.y, raw_sub.right(), raw_sub.bottom());
    if (sub.empty()) {
        return;
    }

    gfx::Rect next[MAX_RECTS];
    size_t next_count = 0;
    bool overflowed = false;

    for (size_t i = 0; i < count_; i++) {
        gfx::Rect pieces[4];
        size_t n = split_rect_minus(rects_[i], sub, pieces);
        for (size_t j = 0; j < n; j++) {
            if (next_count < MAX_RECTS) {
                next[next_count++] = pieces[j];
            } else {
                overflowed = true;
            }
        }
    }

    if (overflowed && conservative_overflow) {
        /* Safe over-approximation for damage regions: keep original bounding box. */
        collapse_to_extents();
        return;
    }

    count_ = next_count;
    for (size_t i = 0; i < next_count; i++) {
        rects_[i] = next[i];
    }
}

void Region::union_with(const Region &other) {
    for (size_t i = 0; i < other.count_; i++) {
        add(other.rects_[i]);
    }
}

void Region::subtract_region(const Region &other, bool conservative_overflow) {
    for (size_t i = 0; i < other.count_ && count_ > 0; i++) {
        subtract(other.rects_[i], conservative_overflow);
    }
}

void Region::intersect_rect(const gfx::Rect &clip) {
    if (count_ == 0) {
        return;
    }
    if (clip.empty()) {
        count_ = 0;
        return;
    }
    size_t write = 0;
    for (size_t i = 0; i < count_; i++) {
        gfx::Rect inter = rects_[i].intersect(clip);
        if (!inter.empty()) {
            rects_[write++] = inter;
        }
    }
    count_ = write;
}

void Region::translate(int32_t dx, int32_t dy) {
    if (dx == 0 && dy == 0) {
        return;
    }
    size_t write = 0;
    for (size_t i = 0; i < count_; i++) {
        gfx::Rect r = clamp_safe(static_cast<int64_t>(rects_[i].x) + dx,
                                 static_cast<int64_t>(rects_[i].y) + dy,
                                 rects_[i].right() + dx, rects_[i].bottom() + dy);
        if (!r.empty()) {
            rects_[write++] = r;
        }
    }
    count_ = write;
}

gfx::Rect Region::extents() const {
    if (count_ == 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int64_t x0 = rects_[0].x;
    int64_t y0 = rects_[0].y;
    int64_t x1 = rects_[0].right();
    int64_t y1 = rects_[0].bottom();
    for (size_t i = 1; i < count_; i++) {
        if (rects_[i].x < x0) {
            x0 = rects_[i].x;
        }
        if (rects_[i].y < y0) {
            y0 = rects_[i].y;
        }
        if (rects_[i].right() > x1) {
            x1 = rects_[i].right();
        }
        if (rects_[i].bottom() > y1) {
            y1 = rects_[i].bottom();
        }
    }
    return clamp_safe(x0, y0, x1, y1);
}

uint64_t Region::area() const {
    uint64_t total = 0;
    for (size_t i = 0; i < count_; i++) {
        total += static_cast<uint64_t>(rects_[i].w) * static_cast<uint64_t>(rects_[i].h);
    }
    return total;
}

bool Region::contains(int32_t x, int32_t y) const {
    for (size_t i = 0; i < count_; i++) {
        if (x >= rects_[i].x && y >= rects_[i].y && x < rects_[i].right() &&
            y < rects_[i].bottom()) {
            return true;
        }
    }
    return false;
}

bool Region::equals(const Region &other) const {
    if (count_ != other.count_) {
        return false;
    }
    for (size_t i = 0; i < count_; i++) {
        if (!rect_equal(rects_[i], other.rects_[i])) {
            return false;
        }
    }
    return true;
}

} // namespace comp
