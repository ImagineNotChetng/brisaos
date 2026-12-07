#ifndef WINLINUX_UI_LAYOUT_HPP
#define WINLINUX_UI_LAYOUT_HPP

#include "widget.hpp"

namespace ui {

/* Styled container aligning child widgets inside optional background, border, and padding. */
class Box : public Widget {
  public:
    Box();

    void set_background(gfx::Color c) {
        bg_ = c;
        invalidate();
    }
    gfx::Color background() const { return bg_; }

    void set_border(gfx::Color c, int32_t width = 1) {
        border_color_ = c;
        border_width_ = width;
        invalidate();
    }

    void set_corner_radius(int32_t r) {
        radius_ = r;
        invalidate();
    }
    int32_t corner_radius() const { return radius_; }

    void set_content_align(Align horiz, Align vert) {
        align_h_ = horiz;
        align_v_ = vert;
        invalidate_layout();
    }

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;

  private:
    gfx::Color bg_;
    gfx::Color border_color_;
    int32_t border_width_;
    int32_t radius_;
    Align align_h_;
    Align align_v_;
};

/* One-dimensional flex container (horizontal Row or vertical Column). */
class FlexBox : public Widget {
  public:
    enum class Axis : uint8_t {
        Horizontal = 0,
        Vertical = 1,
    };

    explicit FlexBox(Axis axis);

    Axis axis() const { return axis_; }

    void set_gap(int32_t gap) {
        gap_ = gap > 0 ? gap : 0;
        invalidate_layout();
    }
    int32_t gap() const { return gap_; }

    void set_main_align(MainAlign a) {
        main_align_ = a;
        invalidate_layout();
    }
    MainAlign main_align() const { return main_align_; }

    void set_cross_align(Align a) {
        cross_align_ = a;
        invalidate_layout();
    }
    Align cross_align() const { return cross_align_; }

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;

  private:
    Axis axis_;
    int32_t gap_;
    MainAlign main_align_;
    Align cross_align_;
};

class Row : public FlexBox {
  public:
    Row() : FlexBox(Axis::Horizontal) {}
};

class Column : public FlexBox {
  public:
    Column() : FlexBox(Axis::Vertical) {}
};

/* Grid track specification: fixed pixel width/height, auto-fit to content, or fractional share. */
struct TrackSize {
    enum class Kind : uint8_t {
        Fixed = 0,
        Auto = 1,
        Fr = 2,
    };

    Kind kind = Kind::Auto;
    float value = 0.0f;

    static constexpr TrackSize fixed(int32_t px) {
        return TrackSize{Kind::Fixed, static_cast<float>(px > 0 ? px : 0)};
    }
    static constexpr TrackSize auto_size() { return TrackSize{Kind::Auto, 0.0f}; }
    static constexpr TrackSize fr(float weight = 1.0f) {
        return TrackSize{Kind::Fr, weight > 0.0f ? weight : 1.0f};
    }
};

/* Two-dimensional CSS-like Grid layout supporting fixed, auto, and fractional tracks + spans. */
class Grid : public Widget {
  public:
    Grid();

    void clear_tracks();
    void add_column(TrackSize t);
    void add_row(TrackSize t);

    /* Convenience: sets count equal 1fr columns. */
    void set_columns(int32_t count);

    void set_gap(int32_t row_gap, int32_t col_gap);
    int32_t row_gap() const { return row_gap_; }
    int32_t col_gap() const { return col_gap_; }

    void set_cell_align(Align horiz, Align vert);

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;

  private:
    struct Placement {
        Widget *widget;
        int32_t row;
        int32_t col;
        int32_t row_span;
        int32_t col_span;
    };

    void compute_placements(Vec<Placement> &out, int32_t *out_rows, int32_t *out_cols) const;
    void solve_tracks(const Vec<Placement> &places, int32_t num_rows, int32_t num_cols,
                      int32_t avail_w, int32_t avail_h, Vec<int32_t> &col_w,
                      Vec<int32_t> &row_h) const;

    Vec<TrackSize> cols_;
    Vec<TrackSize> rows_;
    int32_t row_gap_;
    int32_t col_gap_;
    Align cell_align_h_;
    Align cell_align_v_;
};

/* Clipped scrollable viewport with vertical/horizontal scrolling, wheel input, and scrollbars. */
class ScrollView : public Widget {
  public:
    ScrollView();

    void set_scroll_enabled(bool horiz, bool vert);
    bool scroll_x_enabled() const { return scroll_x_enabled_; }
    bool scroll_y_enabled() const { return scroll_y_enabled_; }

    int32_t scroll_x() const { return scroll_x_; }
    int32_t scroll_y() const { return scroll_y_; }
    int32_t content_width() const { return content_w_; }
    int32_t content_height() const { return content_h_; }
    int32_t viewport_width() const { return viewport_w_; }
    int32_t viewport_height() const { return viewport_h_; }
    int32_t max_scroll_x() const { return ui::max(0, content_w_ - viewport_w_); }
    int32_t max_scroll_y() const { return ui::max(0, content_h_ - viewport_h_); }

    void set_show_scrollbars(bool show) {
        show_scrollbars_ = show;
        invalidate();
    }

    void scroll_to(int32_t x, int32_t y);
    void scroll_by(int32_t dx, int32_t dy);

    /* Scrolls just enough to bring target_rect (window-logical coords) into the viewport. */
    void scroll_into_view(gfx::Rect target_rect);
    void ensure_child_visible(gfx::Rect child_rect) override { scroll_into_view(child_rect); }

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;
    Widget *hit_test(int32_t x, int32_t y) override;
    bool on_wheel(const WheelEvent &ev) override;
    bool on_pointer(const PointerEvent &ev) override;

    Callback<void(int32_t sx, int32_t sy)> on_scroll;

  private:
    static constexpr int32_t SCROLLBAR_WIDTH = 8;
    static constexpr int32_t SCROLLBAR_PAD = 2;

    void clamp_scroll();
    void arrange_children_scrolled();
    gfx::Rect vbar_track_rect() const;
    gfx::Rect vbar_thumb_rect() const;
    gfx::Rect hbar_track_rect() const;
    gfx::Rect hbar_thumb_rect() const;

    bool scroll_x_enabled_;
    bool scroll_y_enabled_;
    bool show_scrollbars_;
    int32_t scroll_x_;
    int32_t scroll_y_;
    int32_t content_w_;
    int32_t content_h_;
    int32_t viewport_w_;
    int32_t viewport_h_;
    bool dragging_vbar_;
    bool dragging_hbar_;
    int32_t drag_start_mouse_;
    int32_t drag_start_scroll_;
};

} // namespace ui

#endif
