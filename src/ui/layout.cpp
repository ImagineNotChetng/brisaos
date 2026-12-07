#include "layout.hpp"

#include <limits.h>

namespace ui {

namespace {

constexpr int32_t UNCONSTRAINED = 1000000;
constexpr int32_t WHEEL_STEP_PX = 36;

Align resolve_align(AlignSelf self, Align container) {
    switch (self) {
    case AlignSelf::Start:
        return Align::Start;
    case AlignSelf::Center:
        return Align::Center;
    case AlignSelf::End:
        return Align::End;
    case AlignSelf::Stretch:
        return Align::Stretch;
    default:
        return container;
    }
}

bool rect_has_point(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

} // namespace

/* ---------------- Box ---------------- */

Box::Box()
    : bg_(gfx::Color::rgba(0, 0, 0, 0)), border_color_(gfx::Color::rgba(0, 0, 0, 0)),
      border_width_(0), radius_(0), align_h_(Align::Stretch), align_v_(Align::Stretch) {}

Size Box::measure(Size available) {
    int32_t inner_w = (fixed_w_ >= 0) ? ui::max(0, fixed_w_ - padding_.horiz())
                                      : ui::max(0, available.w - padding_.horiz());
    int32_t inner_h = (fixed_h_ >= 0) ? ui::max(0, fixed_h_ - padding_.vert())
                                      : ui::max(0, available.h - padding_.vert());
    int32_t cw = 0;
    int32_t ch = 0;
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        Size cs = c->measure(Size{ui::max(0, inner_w - c->margin().horiz()),
                                  ui::max(0, inner_h - c->margin().vert())});
        cw = ui::max(cw, cs.w + c->margin().horiz());
        ch = ui::max(ch, cs.h + c->margin().vert());
    }
    measured_size_ = apply_constraints(Size{cw + padding_.horiz(), ch + padding_.vert()});
    return measured_size_;
}

void Box::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    gfx::Rect cb = content_bounds();
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        Align ah = resolve_align(c->align_self(), align_h_);
        Align av = resolve_align(c->align_self(), align_v_);
        int32_t x = 0, w = 0, y = 0, h = 0;
        align_axis(ah, cb.x, cb.w, c->measured_size().w, c->margin().left, c->margin().right, &x,
                   &w);
        align_axis(av, cb.y, cb.h, c->measured_size().h, c->margin().top, c->margin().bottom, &y,
                   &h);
        c->arrange(gfx::Rect{x, y, w, h});
    }
}

void Box::paint(PaintContext &ctx) {
    if (bg_.a > 0) {
        if (radius_ > 0) {
            ctx.fill_rounded_rect(bounds_, radius_, bg_);
        } else {
            ctx.fill_rect(bounds_, bg_);
        }
    }
    if (border_width_ > 0 && border_color_.a > 0) {
        if (radius_ > 0) {
            ctx.stroke_rounded_rect(bounds_, radius_, border_width_, border_color_);
        } else {
            ctx.stroke_rect(bounds_, border_width_, border_color_);
        }
    }
    paint_children(ctx);
}

/* ---------------- FlexBox (Row / Column) ---------------- */

FlexBox::FlexBox(Axis axis)
    : axis_(axis), gap_(0), main_align_(MainAlign::Start), cross_align_(Align::Start) {}

Size FlexBox::measure(Size available) {
    bool horiz = (axis_ == Axis::Horizontal);
    int32_t inner_w = (fixed_w_ >= 0) ? ui::max(0, fixed_w_ - padding_.horiz())
                                      : ui::max(0, available.w - padding_.horiz());
    int32_t inner_h = (fixed_h_ >= 0) ? ui::max(0, fixed_h_ - padding_.vert())
                                      : ui::max(0, available.h - padding_.vert());
    int32_t main_avail = horiz ? inner_w : inner_h;
    int32_t cross_avail = horiz ? inner_h : inner_w;

    size_t vis_count = 0;
    int32_t fixed_main = 0;
    float total_flex = 0.0f;
    int32_t max_cross = 0;

    /* Pass 1: measure non-flex children. */
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        vis_count++;
        int32_t m_main = horiz ? c->margin().horiz() : c->margin().vert();
        int32_t m_cross = horiz ? c->margin().vert() : c->margin().horiz();
        if (c->flex() > 0.0f) {
            total_flex += c->flex();
            fixed_main += m_main;
            continue;
        }
        Size child_avail = horiz ? Size{ui::max(0, main_avail - fixed_main - m_main),
                                        ui::max(0, cross_avail - m_cross)}
                                 : Size{ui::max(0, cross_avail - m_cross),
                                        ui::max(0, main_avail - fixed_main - m_main)};
        Size cs = c->measure(child_avail);
        fixed_main += (horiz ? cs.w : cs.h) + m_main;
        max_cross = ui::max(max_cross, (horiz ? cs.h : cs.w) + m_cross);
    }

    int32_t total_gaps = (vis_count > 1) ? static_cast<int32_t>(vis_count - 1) * gap_ : 0;
    int32_t rem_main = ui::max(0, main_avail - fixed_main - total_gaps);

    /* Pass 2: measure flex children with their proportional share. */
    int32_t flex_main = 0;
    if (total_flex > 0.0f) {
        for (size_t i = 0; i < children_.size(); i++) {
            Widget *c = children_[i];
            if (!c->visible() || c->flex() <= 0.0f) {
                continue;
            }
            int32_t m_cross = horiz ? c->margin().vert() : c->margin().horiz();
            int32_t share =
                static_cast<int32_t>((static_cast<float>(rem_main) * c->flex()) / total_flex + 0.5f);
            Size child_avail = horiz ? Size{share, ui::max(0, cross_avail - m_cross)}
                                     : Size{ui::max(0, cross_avail - m_cross), share};
            Size cs = c->measure(child_avail);
            int32_t c_main = ui::max(share, horiz ? cs.w : cs.h);
            flex_main += c_main;
            max_cross = ui::max(max_cross, (horiz ? cs.h : cs.w) + m_cross);
        }
    }

    int32_t total_main = fixed_main + flex_main + total_gaps;
    Size desired = horiz ? Size{total_main + padding_.horiz(), max_cross + padding_.vert()}
                         : Size{max_cross + padding_.horiz(), total_main + padding_.vert()};
    measured_size_ = apply_constraints(desired);
    return measured_size_;
}

void FlexBox::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    gfx::Rect cb = content_bounds();
    bool horiz = (axis_ == Axis::Horizontal);
    int32_t main_start = horiz ? cb.x : cb.y;
    int32_t main_size = horiz ? cb.w : cb.h;
    int32_t cross_start = horiz ? cb.y : cb.x;
    int32_t cross_size = horiz ? cb.h : cb.w;

    Vec<Widget *> vis;
    int32_t non_flex_total = 0;
    float total_flex = 0.0f;
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        vis.push_back(c);
        int32_t m_main = horiz ? c->margin().horiz() : c->margin().vert();
        if (c->flex() > 0.0f) {
            total_flex += c->flex();
            non_flex_total += m_main;
        } else {
            non_flex_total += (horiz ? c->measured_size().w : c->measured_size().h) + m_main;
        }
    }
    if (vis.empty()) {
        return;
    }

    int32_t total_gaps = static_cast<int32_t>(vis.size() - 1) * gap_;
    int32_t rem = ui::max(0, main_size - non_flex_total - total_gaps);

    Vec<int32_t> child_mains;
    child_mains.reserve(vis.size());
    int32_t used_main = total_gaps;
    int32_t flex_rem = rem;
    float flex_left = total_flex;
    for (size_t i = 0; i < vis.size(); i++) {
        Widget *c = vis[i];
        int32_t m_main = horiz ? c->margin().horiz() : c->margin().vert();
        int32_t cm = 0;
        if (c->flex() > 0.0f && flex_left > 0.0f) {
            if (flex_left <= c->flex() + 1e-5f) {
                cm = flex_rem;
            } else {
                cm = static_cast<int32_t>((static_cast<float>(flex_rem) * c->flex()) / flex_left +
                                          0.5f);
            }
            cm = ui::clamp(cm, horiz ? c->min_width() : c->min_height(),
                           horiz ? c->max_width() : c->max_height());
            flex_rem = ui::max(0, flex_rem - cm);
            flex_left -= c->flex();
        } else {
            cm = horiz ? c->measured_size().w : c->measured_size().h;
        }
        child_mains.push_back(cm);
        used_main += cm + m_main;
    }

    int32_t cursor = main_start;
    int32_t extra_gap = gap_;
    int32_t leftover = ui::max(0, main_size - used_main);
    if (total_flex == 0.0f) {
        if (main_align_ == MainAlign::Center) {
            cursor += leftover / 2;
        } else if (main_align_ == MainAlign::End) {
            cursor += leftover;
        } else if (main_align_ == MainAlign::SpaceBetween && vis.size() > 1) {
            extra_gap = gap_ + leftover / static_cast<int32_t>(vis.size() - 1);
        }
    }

    for (size_t i = 0; i < vis.size(); i++) {
        Widget *c = vis[i];
        int32_t cm = child_mains[i];
        Align ca = resolve_align(c->align_self(), cross_align_);

        int32_t m_before = horiz ? c->margin().left : c->margin().top;
        int32_t m_after = horiz ? c->margin().right : c->margin().bottom;
        int32_t mc_before = horiz ? c->margin().top : c->margin().left;
        int32_t mc_after = horiz ? c->margin().bottom : c->margin().right;

        int32_t c_pos = cursor + m_before;
        int32_t x_pos = 0, x_sz = 0;
        int32_t c_cross_meas = horiz ? c->measured_size().h : c->measured_size().w;
        align_axis(ca, cross_start, cross_size, c_cross_meas, mc_before, mc_after, &x_pos, &x_sz);

        if (horiz) {
            c->arrange(gfx::Rect{c_pos, x_pos, cm, x_sz});
        } else {
            c->arrange(gfx::Rect{x_pos, c_pos, x_sz, cm});
        }
        cursor += m_before + cm + m_after + extra_gap;
    }
}

/* ---------------- Grid ---------------- */

Grid::Grid()
    : row_gap_(0), col_gap_(0), cell_align_h_(Align::Stretch), cell_align_v_(Align::Stretch) {}

void Grid::clear_tracks() {
    cols_.clear();
    rows_.clear();
    invalidate_layout();
}

void Grid::add_column(TrackSize t) {
    cols_.push_back(t);
    invalidate_layout();
}

void Grid::add_row(TrackSize t) {
    rows_.push_back(t);
    invalidate_layout();
}

void Grid::set_columns(int32_t count) {
    cols_.clear();
    for (int32_t i = 0; i < count; i++) {
        cols_.push_back(TrackSize::fr(1.0f));
    }
    invalidate_layout();
}

void Grid::set_gap(int32_t row_gap, int32_t col_gap) {
    row_gap_ = row_gap > 0 ? row_gap : 0;
    col_gap_ = col_gap > 0 ? col_gap : 0;
    invalidate_layout();
}

void Grid::set_cell_align(Align horiz, Align vert) {
    cell_align_h_ = horiz;
    cell_align_v_ = vert;
    invalidate_layout();
}

void Grid::compute_placements(Vec<Placement> &out, int32_t *out_rows, int32_t *out_cols) const {
    out.clear();
    int32_t num_cols = cols_.empty() ? 1 : static_cast<int32_t>(cols_.size());
    int32_t num_rows = static_cast<int32_t>(rows_.size());
    int32_t auto_r = 0;
    int32_t auto_c = 0;

    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        int32_t r = c->grid_row();
        int32_t col = c->grid_col();
        int32_t rs = c->grid_row_span();
        int32_t cs = c->grid_col_span();
        if (r < 0 || col < 0) {
            if (auto_c + cs > num_cols && auto_c > 0) {
                auto_r++;
                auto_c = 0;
            }
            r = auto_r;
            col = auto_c;
            auto_c += cs;
            if (auto_c >= num_cols) {
                auto_r++;
                auto_c = 0;
            }
        }
        if (col + cs > num_cols) {
            num_cols = col + cs;
        }
        if (r + rs > num_rows) {
            num_rows = r + rs;
        }
        out.push_back(Placement{c, r, col, rs, cs});
    }
    *out_rows = num_rows;
    *out_cols = num_cols;
}

void Grid::solve_tracks(const Vec<Placement> &places, int32_t num_rows, int32_t num_cols,
                        int32_t avail_w, int32_t avail_h, Vec<int32_t> &col_w,
                        Vec<int32_t> &row_h) const {
    col_w.clear();
    row_h.clear();
    for (int32_t c = 0; c < num_cols; c++) {
        TrackSize t = (static_cast<size_t>(c) < cols_.size()) ? cols_[static_cast<size_t>(c)]
                                                              : TrackSize::auto_size();
        col_w.push_back(t.kind == TrackSize::Kind::Fixed ? static_cast<int32_t>(t.value) : 0);
    }
    for (int32_t r = 0; r < num_rows; r++) {
        TrackSize t = (static_cast<size_t>(r) < rows_.size()) ? rows_[static_cast<size_t>(r)]
                                                              : TrackSize::auto_size();
        row_h.push_back(t.kind == TrackSize::Kind::Fixed ? static_cast<int32_t>(t.value) : 0);
    }

    /* 1. Measure children to populate Auto columns and rows. */
    Vec<Size> child_sizes;
    child_sizes.reserve(places.size());
    for (size_t i = 0; i < places.size(); i++) {
        const Placement &p = places[i];
        int32_t est_w = avail_w;
        if (p.col_span == 1 && static_cast<size_t>(p.col) < cols_.size() &&
            cols_[static_cast<size_t>(p.col)].kind == TrackSize::Kind::Fixed) {
            est_w = col_w[static_cast<size_t>(p.col)];
        }
        Size s = p.widget->measure(Size{ui::max(0, est_w - p.widget->margin().horiz()),
                                        ui::max(0, avail_h - p.widget->margin().vert())});
        Size total{s.w + p.widget->margin().horiz(), s.h + p.widget->margin().vert()};
        child_sizes.push_back(total);
        if (p.col_span == 1) {
            TrackSize ct = (static_cast<size_t>(p.col) < cols_.size())
                               ? cols_[static_cast<size_t>(p.col)]
                               : TrackSize::auto_size();
            if (ct.kind == TrackSize::Kind::Auto) {
                col_w[static_cast<size_t>(p.col)] =
                    ui::max(col_w[static_cast<size_t>(p.col)], total.w);
            }
        }
    }

    /* 2. Distribute remaining horizontal space among Fr columns. */
    int32_t col_gaps = num_cols > 1 ? (num_cols - 1) * col_gap_ : 0;
    int32_t fixed_auto_w = col_gaps;
    float total_col_fr = 0.0f;
    for (int32_t c = 0; c < num_cols; c++) {
        TrackSize t = (static_cast<size_t>(c) < cols_.size()) ? cols_[static_cast<size_t>(c)]
                                                              : TrackSize::auto_size();
        if (t.kind == TrackSize::Kind::Fr) {
            total_col_fr += t.value;
        } else {
            fixed_auto_w += col_w[static_cast<size_t>(c)];
        }
    }
    if (total_col_fr > 0.0f) {
        int32_t rem_w = ui::max(0, avail_w - fixed_auto_w);
        int32_t left_w = rem_w;
        float left_fr = total_col_fr;
        for (int32_t c = 0; c < num_cols; c++) {
            TrackSize t = (static_cast<size_t>(c) < cols_.size()) ? cols_[static_cast<size_t>(c)]
                                                                  : TrackSize::auto_size();
            if (t.kind == TrackSize::Kind::Fr) {
                int32_t share = (left_fr <= t.value + 1e-5f)
                                    ? left_w
                                    : static_cast<int32_t>(
                                          (static_cast<float>(left_w) * t.value) / left_fr + 0.5f);
                col_w[static_cast<size_t>(c)] = ui::max(0, share);
                left_w = ui::max(0, left_w - share);
                left_fr -= t.value;
            }
        }
    }

    /* 3. Re-measure children against exact column spans to get accurate row heights. */
    for (size_t i = 0; i < places.size(); i++) {
        const Placement &p = places[i];
        int32_t span_w = (p.col_span > 1) ? (p.col_span - 1) * col_gap_ : 0;
        for (int32_t c = p.col; c < p.col + p.col_span; c++) {
            span_w += col_w[static_cast<size_t>(c)];
        }
        Size s = p.widget->measure(Size{ui::max(0, span_w - p.widget->margin().horiz()),
                                        ui::max(0, avail_h - p.widget->margin().vert())});
        int32_t total_h = s.h + p.widget->margin().vert();
        if (p.row_span == 1) {
            TrackSize rt = (static_cast<size_t>(p.row) < rows_.size())
                               ? rows_[static_cast<size_t>(p.row)]
                               : TrackSize::auto_size();
            if (rt.kind == TrackSize::Kind::Auto) {
                row_h[static_cast<size_t>(p.row)] =
                    ui::max(row_h[static_cast<size_t>(p.row)], total_h);
            }
        } else {
            /* Expand last Auto row in span if spanning widget exceeds combined height. */
            int32_t cur_h = (p.row_span - 1) * row_gap_;
            int32_t last_auto = -1;
            for (int32_t r = p.row; r < p.row + p.row_span; r++) {
                cur_h += row_h[static_cast<size_t>(r)];
                TrackSize rt = (static_cast<size_t>(r) < rows_.size())
                                   ? rows_[static_cast<size_t>(r)]
                                   : TrackSize::auto_size();
                if (rt.kind == TrackSize::Kind::Auto) {
                    last_auto = r;
                }
            }
            if (last_auto >= 0 && total_h > cur_h) {
                row_h[static_cast<size_t>(last_auto)] += (total_h - cur_h);
            }
        }
    }

    /* 4. Distribute remaining vertical space among Fr rows. */
    int32_t row_gaps = num_rows > 1 ? (num_rows - 1) * row_gap_ : 0;
    int32_t fixed_auto_h = row_gaps;
    float total_row_fr = 0.0f;
    for (int32_t r = 0; r < num_rows; r++) {
        TrackSize t = (static_cast<size_t>(r) < rows_.size()) ? rows_[static_cast<size_t>(r)]
                                                              : TrackSize::auto_size();
        if (t.kind == TrackSize::Kind::Fr) {
            total_row_fr += t.value;
        } else {
            fixed_auto_h += row_h[static_cast<size_t>(r)];
        }
    }
    if (total_row_fr > 0.0f) {
        int32_t rem_h = ui::max(0, avail_h - fixed_auto_h);
        int32_t left_h = rem_h;
        float left_fr = total_row_fr;
        for (int32_t r = 0; r < num_rows; r++) {
            TrackSize t = (static_cast<size_t>(r) < rows_.size()) ? rows_[static_cast<size_t>(r)]
                                                                  : TrackSize::auto_size();
            if (t.kind == TrackSize::Kind::Fr) {
                int32_t share = (left_fr <= t.value + 1e-5f)
                                    ? left_h
                                    : static_cast<int32_t>(
                                          (static_cast<float>(left_h) * t.value) / left_fr + 0.5f);
                row_h[static_cast<size_t>(r)] = ui::max(0, share);
                left_h = ui::max(0, left_h - share);
                left_fr -= t.value;
            }
        }
    }
}

Size Grid::measure(Size available) {
    Vec<Placement> places;
    int32_t num_rows = 0, num_cols = 0;
    compute_placements(places, &num_rows, &num_cols);

    int32_t inner_w = (fixed_w_ >= 0) ? ui::max(0, fixed_w_ - padding_.horiz())
                                      : ui::max(0, available.w - padding_.horiz());
    int32_t inner_h = (fixed_h_ >= 0) ? ui::max(0, fixed_h_ - padding_.vert())
                                      : ui::max(0, available.h - padding_.vert());

    Vec<int32_t> col_w, row_h;
    solve_tracks(places, num_rows, num_cols, inner_w, inner_h, col_w, row_h);

    int32_t tw = num_cols > 1 ? (num_cols - 1) * col_gap_ : 0;
    for (int32_t c = 0; c < num_cols; c++) {
        tw += col_w[static_cast<size_t>(c)];
    }
    int32_t th = num_rows > 1 ? (num_rows - 1) * row_gap_ : 0;
    for (int32_t r = 0; r < num_rows; r++) {
        th += row_h[static_cast<size_t>(r)];
    }
    measured_size_ = apply_constraints(Size{tw + padding_.horiz(), th + padding_.vert()});
    return measured_size_;
}

void Grid::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    gfx::Rect cb = content_bounds();

    Vec<Placement> places;
    int32_t num_rows = 0, num_cols = 0;
    compute_placements(places, &num_rows, &num_cols);
    if (places.empty()) {
        return;
    }

    Vec<int32_t> col_w, row_h;
    solve_tracks(places, num_rows, num_cols, cb.w, cb.h, col_w, row_h);

    Vec<int32_t> col_x, row_y;
    int32_t cx = cb.x;
    for (int32_t c = 0; c < num_cols; c++) {
        col_x.push_back(cx);
        cx += col_w[static_cast<size_t>(c)] + col_gap_;
    }
    int32_t ry = cb.y;
    for (int32_t r = 0; r < num_rows; r++) {
        row_y.push_back(ry);
        ry += row_h[static_cast<size_t>(r)] + row_gap_;
    }

    for (size_t i = 0; i < places.size(); i++) {
        const Placement &p = places[i];
        int32_t sx = col_x[static_cast<size_t>(p.col)];
        int32_t sy = row_y[static_cast<size_t>(p.row)];
        int32_t sw = (p.col_span > 1) ? (p.col_span - 1) * col_gap_ : 0;
        for (int32_t c = p.col; c < p.col + p.col_span; c++) {
            sw += col_w[static_cast<size_t>(c)];
        }
        int32_t sh = (p.row_span > 1) ? (p.row_span - 1) * row_gap_ : 0;
        for (int32_t r = p.row; r < p.row + p.row_span; r++) {
            sh += row_h[static_cast<size_t>(r)];
        }

        Align ah = resolve_align(p.widget->align_self(), cell_align_h_);
        Align av = resolve_align(p.widget->align_self(), cell_align_v_);
        int32_t x = 0, w = 0, y = 0, h = 0;
        align_axis(ah, sx, sw, p.widget->measured_size().w, p.widget->margin().left,
                   p.widget->margin().right, &x, &w);
        align_axis(av, sy, sh, p.widget->measured_size().h, p.widget->margin().top,
                   p.widget->margin().bottom, &y, &h);
        p.widget->arrange(gfx::Rect{x, y, w, h});
    }
}

/* ---------------- ScrollView ---------------- */

ScrollView::ScrollView()
    : scroll_x_enabled_(false), scroll_y_enabled_(true), show_scrollbars_(true), scroll_x_(0),
      scroll_y_(0), content_w_(0), content_h_(0), viewport_w_(0), viewport_h_(0),
      dragging_vbar_(false), dragging_hbar_(false), drag_start_mouse_(0), drag_start_scroll_(0) {}

void ScrollView::set_scroll_enabled(bool horiz, bool vert) {
    scroll_x_enabled_ = horiz;
    scroll_y_enabled_ = vert;
    clamp_scroll();
    invalidate_layout();
}

void ScrollView::clamp_scroll() {
    scroll_x_ = scroll_x_enabled_ ? ui::clamp(scroll_x_, 0, max_scroll_x()) : 0;
    scroll_y_ = scroll_y_enabled_ ? ui::clamp(scroll_y_, 0, max_scroll_y()) : 0;
}

void ScrollView::scroll_to(int32_t x, int32_t y) {
    int32_t old_x = scroll_x_;
    int32_t old_y = scroll_y_;
    scroll_x_ = x;
    scroll_y_ = y;
    clamp_scroll();
    if (scroll_x_ != old_x || scroll_y_ != old_y) {
        arrange_children_scrolled();
        invalidate();
        if (on_scroll) {
            on_scroll(scroll_x_, scroll_y_);
        }
    }
}

void ScrollView::scroll_by(int32_t dx, int32_t dy) {
    scroll_to(scroll_x_ + dx, scroll_y_ + dy);
}

void ScrollView::scroll_into_view(gfx::Rect target_rect) {
    gfx::Rect vp = content_bounds();
    if (vp.empty() || target_rect.empty()) {
        return;
    }
    int32_t dx = 0;
    int32_t dy = 0;
    if (scroll_y_enabled_) {
        if (target_rect.y < vp.y) {
            dy = target_rect.y - vp.y;
        } else if (target_rect.bottom() > vp.bottom()) {
            dy = static_cast<int32_t>(target_rect.bottom() - vp.bottom());
        }
    }
    if (scroll_x_enabled_) {
        if (target_rect.x < vp.x) {
            dx = target_rect.x - vp.x;
        } else if (target_rect.right() > vp.right()) {
            dx = static_cast<int32_t>(target_rect.right() - vp.right());
        }
    }
    if (dx != 0 || dy != 0) {
        scroll_by(dx, dy);
    }
}

Size ScrollView::measure(Size available) {
    int32_t vp_w = (fixed_w_ >= 0) ? ui::max(0, fixed_w_ - padding_.horiz())
                                   : ui::max(0, available.w - padding_.horiz());
    int32_t vp_h = (fixed_h_ >= 0) ? ui::max(0, fixed_h_ - padding_.vert())
                                   : ui::max(0, available.h - padding_.vert());
    int32_t child_avail_w = scroll_x_enabled_ ? UNCONSTRAINED : vp_w;
    int32_t child_avail_h = scroll_y_enabled_ ? UNCONSTRAINED : vp_h;

    content_w_ = 0;
    content_h_ = 0;
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        Size cs = c->measure(Size{ui::max(0, child_avail_w - c->margin().horiz()),
                                  ui::max(0, child_avail_h - c->margin().vert())});
        content_w_ = ui::max(content_w_, cs.w + c->margin().horiz());
        content_h_ = ui::max(content_h_, cs.h + c->margin().vert());
    }

    int32_t des_w = scroll_x_enabled_ ? ui::min(vp_w, content_w_) : content_w_;
    int32_t des_h = scroll_y_enabled_ ? ui::min(vp_h, content_h_) : content_h_;
    measured_size_ = apply_constraints(Size{des_w + padding_.horiz(), des_h + padding_.vert()});
    return measured_size_;
}

void ScrollView::arrange_children_scrolled() {
    gfx::Rect cb = content_bounds();
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        int32_t cw = scroll_x_enabled_ ? ui::max(cb.w, c->measured_size().w)
                                       : ui::max(0, cb.w - c->margin().horiz());
        int32_t ch = scroll_y_enabled_ ? ui::max(cb.h, c->measured_size().h)
                                       : ui::max(0, cb.h - c->margin().vert());
        c->arrange(gfx::Rect{cb.x + c->margin().left - scroll_x_,
                             cb.y + c->margin().top - scroll_y_, cw, ch});
    }
}

void ScrollView::arrange(gfx::Rect bounds) {
    bounds_ = bounds;
    layout_dirty_ = false;
    gfx::Rect cb = content_bounds();
    viewport_w_ = cb.w;
    viewport_h_ = cb.h;

    /* Re-measure child width if vertical-only scroll view narrowed. */
    int32_t child_avail_w = scroll_x_enabled_ ? UNCONSTRAINED : viewport_w_;
    int32_t child_avail_h = scroll_y_enabled_ ? UNCONSTRAINED : viewport_h_;
    content_w_ = 0;
    content_h_ = 0;
    for (size_t i = 0; i < children_.size(); i++) {
        Widget *c = children_[i];
        if (!c->visible()) {
            continue;
        }
        Size cs = c->measure(Size{ui::max(0, child_avail_w - c->margin().horiz()),
                                  ui::max(0, child_avail_h - c->margin().vert())});
        content_w_ = ui::max(content_w_, cs.w + c->margin().horiz());
        content_h_ = ui::max(content_h_, cs.h + c->margin().vert());
    }
    clamp_scroll();
    arrange_children_scrolled();
}

gfx::Rect ScrollView::vbar_track_rect() const {
    if (!show_scrollbars_ || !scroll_y_enabled_ || max_scroll_y() <= 0 || viewport_h_ <= 16) {
        return gfx::Rect{0, 0, 0, 0};
    }
    gfx::Rect cb = content_bounds();
    int32_t bottom_pad = (scroll_x_enabled_ && max_scroll_x() > 0) ? SCROLLBAR_WIDTH + 4 : 2;
    return gfx::Rect{cb.x + cb.w - SCROLLBAR_WIDTH - SCROLLBAR_PAD, cb.y + 2, SCROLLBAR_WIDTH,
                     ui::max(0, cb.h - bottom_pad - 2)};
}

gfx::Rect ScrollView::vbar_thumb_rect() const {
    gfx::Rect track = vbar_track_rect();
    if (track.empty() || content_h_ <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int32_t thumb_h =
        ui::clamp(static_cast<int32_t>((static_cast<int64_t>(track.h) * viewport_h_) / content_h_),
                  20, track.h);
    int32_t travel = ui::max(1, track.h - thumb_h);
    int32_t thumb_y =
        track.y + static_cast<int32_t>((static_cast<int64_t>(scroll_y_) * travel) / max_scroll_y());
    return gfx::Rect{track.x, thumb_y, track.w, thumb_h};
}

gfx::Rect ScrollView::hbar_track_rect() const {
    if (!show_scrollbars_ || !scroll_x_enabled_ || max_scroll_x() <= 0 || viewport_w_ <= 16) {
        return gfx::Rect{0, 0, 0, 0};
    }
    gfx::Rect cb = content_bounds();
    int32_t right_pad = (scroll_y_enabled_ && max_scroll_y() > 0) ? SCROLLBAR_WIDTH + 4 : 2;
    return gfx::Rect{cb.x + 2, cb.y + cb.h - SCROLLBAR_WIDTH - SCROLLBAR_PAD,
                     ui::max(0, cb.w - right_pad - 2), SCROLLBAR_WIDTH};
}

gfx::Rect ScrollView::hbar_thumb_rect() const {
    gfx::Rect track = hbar_track_rect();
    if (track.empty() || content_w_ <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    int32_t thumb_w =
        ui::clamp(static_cast<int32_t>((static_cast<int64_t>(track.w) * viewport_w_) / content_w_),
                  20, track.w);
    int32_t travel = ui::max(1, track.w - thumb_w);
    int32_t thumb_x =
        track.x + static_cast<int32_t>((static_cast<int64_t>(scroll_x_) * travel) / max_scroll_x());
    return gfx::Rect{thumb_x, track.y, thumb_w, track.h};
}

void ScrollView::paint(PaintContext &ctx) {
    gfx::Rect cb = content_bounds();
    if (cb.empty()) {
        return;
    }
    if (ctx.push_clip(cb)) {
        paint_children(ctx);

        gfx::Rect vt = vbar_track_rect();
        if (!vt.empty()) {
            ctx.fill_rounded_rect(vt, SCROLLBAR_WIDTH / 2, gfx::Color::rgba(128, 128, 128, 36));
            gfx::Rect thumb = vbar_thumb_rect();
            ctx.fill_rounded_rect(thumb, SCROLLBAR_WIDTH / 2,
                                  dragging_vbar_ ? gfx::Color::rgba(128, 128, 128, 190)
                                                 : gfx::Color::rgba(128, 128, 128, 128));
        }
        gfx::Rect ht = hbar_track_rect();
        if (!ht.empty()) {
            ctx.fill_rounded_rect(ht, SCROLLBAR_WIDTH / 2, gfx::Color::rgba(128, 128, 128, 36));
            gfx::Rect thumb = hbar_thumb_rect();
            ctx.fill_rounded_rect(thumb, SCROLLBAR_WIDTH / 2,
                                  dragging_hbar_ ? gfx::Color::rgba(128, 128, 128, 190)
                                                 : gfx::Color::rgba(128, 128, 128, 128));
        }
        ctx.pop_clip();
    }
}

Widget *ScrollView::hit_test(int32_t x, int32_t y) {
    gfx::Rect cb = content_bounds();
    if (!visible_ || !rect_has_point(cb, x, y)) {
        return nullptr;
    }
    if (rect_has_point(vbar_track_rect(), x, y) || rect_has_point(hbar_track_rect(), x, y)) {
        return this;
    }
    Widget *child_hit = hit_test_children(x, y);
    return child_hit ? child_hit : this;
}

bool ScrollView::on_wheel(const WheelEvent &ev) {
    int32_t old_x = scroll_x_;
    int32_t old_y = scroll_y_;
    int32_t step_x = ev.dx * (WHEEL_STEP_PX / 12);
    int32_t step_y = ev.dy * (WHEEL_STEP_PX / 12);
    if (ev.dy != 0 && step_y == 0) {
        step_y = ev.dy > 0 ? WHEEL_STEP_PX : -WHEEL_STEP_PX;
    }
    if (ev.dx != 0 && step_x == 0) {
        step_x = ev.dx > 0 ? WHEEL_STEP_PX : -WHEEL_STEP_PX;
    }
    if ((ev.modifiers & MOD_SHIFT) && scroll_x_enabled_ && step_x == 0) {
        step_x = step_y;
        step_y = 0;
    }
    scroll_by(step_x, step_y);
    return (scroll_x_ != old_x || scroll_y_ != old_y);
}

bool ScrollView::on_pointer(const PointerEvent &ev) {
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        gfx::Rect vthumb = vbar_thumb_rect();
        gfx::Rect vtrack = vbar_track_rect();
        if (rect_has_point(vthumb, ev.x, ev.y)) {
            dragging_vbar_ = true;
            drag_start_mouse_ = ev.y;
            drag_start_scroll_ = scroll_y_;
            invalidate();
            return true;
        }
        if (rect_has_point(vtrack, ev.x, ev.y)) {
            int32_t page = ui::max(24, viewport_h_ - 24);
            scroll_by(0, ev.y < vthumb.y ? -page : page);
            return true;
        }
        gfx::Rect hthumb = hbar_thumb_rect();
        gfx::Rect htrack = hbar_track_rect();
        if (rect_has_point(hthumb, ev.x, ev.y)) {
            dragging_hbar_ = true;
            drag_start_mouse_ = ev.x;
            drag_start_scroll_ = scroll_x_;
            invalidate();
            return true;
        }
        if (rect_has_point(htrack, ev.x, ev.y)) {
            int32_t page = ui::max(24, viewport_w_ - 24);
            scroll_by(ev.x < hthumb.x ? -page : page, 0);
            return true;
        }
    } else if (ev.kind == PointerEventKind::Motion) {
        if (dragging_vbar_ && max_scroll_y() > 0) {
            gfx::Rect track = vbar_track_rect();
            gfx::Rect thumb = vbar_thumb_rect();
            int32_t travel = ui::max(1, track.h - thumb.h);
            int32_t delta = ev.y - drag_start_mouse_;
            int32_t target = drag_start_scroll_ +
                             static_cast<int32_t>((static_cast<int64_t>(delta) * max_scroll_y()) /
                                                  travel);
            scroll_to(scroll_x_, target);
            return true;
        }
        if (dragging_hbar_ && max_scroll_x() > 0) {
            gfx::Rect track = hbar_track_rect();
            gfx::Rect thumb = hbar_thumb_rect();
            int32_t travel = ui::max(1, track.w - thumb.w);
            int32_t delta = ev.x - drag_start_mouse_;
            int32_t target = drag_start_scroll_ +
                             static_cast<int32_t>((static_cast<int64_t>(delta) * max_scroll_x()) /
                                                  travel);
            scroll_to(target, scroll_y_);
            return true;
        }
    } else if (ev.kind == PointerEventKind::Up) {
        if (dragging_vbar_ || dragging_hbar_) {
            dragging_vbar_ = false;
            dragging_hbar_ = false;
            invalidate();
            return true;
        }
    }
    return false;
}

} // namespace ui
