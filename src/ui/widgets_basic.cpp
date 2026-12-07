#include "widgets.hpp"

#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>

namespace ui {

namespace {

WidgetPalette g_palette{};

bool pt_in_rect(gfx::Rect r, int32_t x, int32_t y) {
    return !r.empty() && x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/* Draws a crisp vector checkmark inside box (x, y, size, size). */
void draw_checkmark(PaintContext &ctx, int32_t x, int32_t y, int32_t size, gfx::Color c) {
    int32_t x0 = x + size * 22 / 100;
    int32_t y0 = y + size * 52 / 100;
    int32_t x1 = x + size * 43 / 100;
    int32_t y1 = y + size * 73 / 100;
    int32_t x2 = x + size * 78 / 100;
    int32_t y2 = y + size * 29 / 100;
    ctx.draw_line_thick(x0, y0, x1, y1, 2, c);
    ctx.draw_line_thick(x1, y1, x2, y2, 2, c);
}

size_t utf8_prev_boundary(const char *s, size_t pos) {
    if (pos == 0) {
        return 0;
    }
    pos--;
    while (pos > 0 && (static_cast<uint8_t>(s[pos]) & 0xc0u) == 0x80u) {
        pos--;
    }
    return pos;
}

size_t utf8_next_boundary(const char *s, size_t len, size_t pos) {
    if (pos >= len) {
        return len;
    }
    pos++;
    while (pos < len && (static_cast<uint8_t>(s[pos]) & 0xc0u) == 0x80u) {
        pos++;
    }
    return pos;
}

} // namespace

const WidgetPalette &active_palette() {
    return g_palette;
}

void set_active_palette(const WidgetPalette &p) {
    g_palette = p;
}

void draw_focus_indicator(PaintContext &ctx, gfx::Rect r, int32_t radius) {
    if (r.empty()) {
        return;
    }
    const WidgetPalette &pal = active_palette();
    gfx::Rect outer{r.x - 2, r.y - 2, r.w + 4, r.h + 4};
    gfx::Rect inner{r.x - 1, r.y - 1, r.w + 2, r.h + 2};
    ctx.stroke_rounded_rect(inner, radius + 1, 1, pal.focus_inner);
    ctx.stroke_rounded_rect(outer, radius + 2, 2, pal.focus_outer);
}

/* ---------------- 1. Label ---------------- */

Label::Label(const char *text, TextStyle style)
    : text_(text ? text : ""), style_(style), align_(gfx::TextAlign::Left), wrap_(false),
      secondary_(false), has_custom_color_(false), custom_color_(gfx::Color::rgb(0, 0, 0)) {}

void Label::set_text(const char *text) {
    if (text_ == (text ? text : "")) {
        return;
    }
    text_ = text ? text : "";
    invalidate_layout();
    invalidate();
}

void Label::set_style(TextStyle style) {
    if (style_ != style) {
        style_ = style;
        invalidate_layout();
        invalidate();
    }
}

void Label::set_align(gfx::TextAlign align) {
    align_ = align;
    invalidate();
}

void Label::set_wrap(bool wrap) {
    if (wrap_ != wrap) {
        wrap_ = wrap;
        invalidate_layout();
    }
}

void Label::set_secondary(bool secondary) {
    secondary_ = secondary;
    invalidate();
}

void Label::set_color(gfx::Color c) {
    has_custom_color_ = true;
    custom_color_ = c;
    invalidate();
}

void Label::clear_custom_color() {
    has_custom_color_ = false;
    invalidate();
}

Size Label::measure(Size available) {
    gfx::TextOptions opts;
    opts.align = align_;
    if (wrap_ && available.w > padding_.horiz()) {
        opts.max_width = available.w - padding_.horiz();
    }
    gfx::TextMetrics m = fonts().measure_style(style_, text_.c_str(), opts);
    int32_t min_h = static_cast<int32_t>(
        static_cast<float>(fonts().style_logical_px(style_)) * fonts().text_scale() * 1.3f + 0.5f);
    Size desired{m.width + padding_.horiz(), ui::max(m.height, min_h) + padding_.vert()};
    measured_size_ = apply_constraints(desired);
    return measured_size_;
}

void Label::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    const gfx::Font *f = fonts().get_style(style_, ctx.scale_120());
    if (!f || text_.empty()) {
        return;
    }
    gfx::Color col = !effectively_enabled()
                         ? pal.text_disabled
                         : (has_custom_color_ ? custom_color_
                                              : (secondary_ ? pal.text_secondary
                                                            : pal.text_primary));
    gfx::Rect cb = content_bounds();
    gfx::TextOptions opts;
    opts.align = align_;
    if (wrap_ || align_ != gfx::TextAlign::Left) {
        opts.max_width = cb.w;
    }
    int32_t line_h_logical = phys_to_logical(f->line_height(), ctx.scale_120());
    int32_t y = wrap_ ? cb.y : cb.y + ui::max(0, (cb.h - line_h_logical) / 2);
    if (ctx.push_clip(cb)) {
        ctx.draw_text(*f, cb.x, y, text_.c_str(), col, opts);
        ctx.pop_clip();
    }
}

/* ---------------- 2. Button ---------------- */

Button::Button(const char *label, ButtonVariant variant)
    : label_(label ? label : ""), variant_(variant), pressed_(false) {
    focusable_ = true;
    padding_ = Insets{6, 14, 6, 14};
}

void Button::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
    invalidate();
}

void Button::set_variant(ButtonVariant variant) {
    variant_ = variant;
    invalidate();
}

void Button::set_icon_name(const char *icon_name) {
    icon_name_ = icon_name ? icon_name : "";
    invalidate_layout();
    invalidate();
}

void Button::click() {
    if (!effectively_enabled()) {
        return;
    }
    if (on_click) {
        on_click();
    }
}

Size Button::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t icon_extra = icon_name_.empty() ? 0 : (label_.empty() ? 16 : 22);
    int32_t w = ui::max(64, m.width + icon_extra + padding_.horiz());
    int32_t h = ui::max(32, m.height + padding_.vert());
    measured_size_ = apply_constraints(Size{w, h});
    return measured_size_;
}

void Button::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Color bg = pal.ctrl_fill;
    gfx::Color border = pal.ctrl_border;
    gfx::Color fg = pal.text_primary;

    if (variant_ == ButtonVariant::Accent) {
        bg = !en ? pal.ctrl_disabled
                 : (pressed_ ? pal.accent_pressed : (hovered_ ? pal.accent_hover : pal.accent));
        border = bg;
        fg = !en ? pal.text_disabled : pal.text_on_accent;
    } else if (variant_ == ButtonVariant::Subtle) {
        bg = !en ? gfx::Color::rgba(0, 0, 0, 0)
                 : (pressed_ ? pal.ctrl_pressed
                             : (hovered_ ? pal.ctrl_hover : gfx::Color::rgba(0, 0, 0, 0)));
        border = gfx::Color::rgba(0, 0, 0, 0);
        fg = !en ? pal.text_disabled : pal.text_primary;
    } else {
        bg = !en ? pal.ctrl_disabled
                 : (pressed_ ? pal.ctrl_pressed : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill));
        border = !en ? pal.divider : pal.ctrl_border;
        fg = !en ? pal.text_disabled : pal.text_primary;
    }

    if (bg.a > 0) {
        ctx.fill_rounded_rect(bounds_, pal.radius_ctrl, bg);
    }
    if (border.a > 0 && pal.border_width > 0) {
        ctx.stroke_rounded_rect(bounds_, pal.radius_ctrl, pal.border_width, border);
    }

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && !label_.empty()) {
        gfx::TextMetrics pm = f->measure_text(label_.c_str());
        int32_t lw = phys_to_logical(pm.width, ctx.scale_120());
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t tx = bounds_.x + ui::max(padding_.left, (bounds_.w - lw) / 2);
        int32_t ty = bounds_.y + ui::max(0, (bounds_.h - lh) / 2);
        if (ctx.push_clip(bounds_)) {
            ctx.draw_text(*f, tx, ty, label_.c_str(), fg);
            ctx.pop_clip();
        }
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool Button::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was_pressed = pressed_;
        pressed_ = false;
        invalidate();
        if (was_pressed && pt_in_rect(bounds_, ev.x, ev.y)) {
            click();
        }
        return true;
    }
    return false;
}

bool Button::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        click();
        return true;
    }
    return false;
}

void Button::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 3. TextBox ---------------- */

TextBox::TextBox(const char *placeholder, bool multiline)
    : placeholder_(placeholder ? placeholder : ""), caret_(0), multiline_(multiline),
      password_(false), read_only_(false) {
    focusable_ = true;
    padding_ = Insets{6, 10, 6, 10};
}

void TextBox::set_text(const char *text) {
    text_ = text ? text : "";
    caret_ = text_.size();
    invalidate();
}

void TextBox::set_placeholder(const char *placeholder) {
    placeholder_ = placeholder ? placeholder : "";
    invalidate();
}

void TextBox::set_multiline(bool multiline) {
    multiline_ = multiline;
    invalidate_layout();
}

void TextBox::set_password(bool password) {
    password_ = password;
    invalidate();
}

void TextBox::set_read_only(bool read_only) {
    read_only_ = read_only;
    invalidate();
}

void TextBox::set_caret_pos(size_t pos) {
    caret_ = ui::min(pos, text_.size());
    invalidate();
}

void TextBox::insert_text(const char *utf8, size_t len) {
    if (read_only_ || !utf8 || len == 0) {
        return;
    }
    if (text_.insert(caret_, utf8, len)) {
        caret_ += len;
        invalidate();
        if (on_change) {
            on_change(text_);
        }
    }
}

void TextBox::delete_backward() {
    if (read_only_ || caret_ == 0) {
        return;
    }
    size_t prev = utf8_prev_boundary(text_.c_str(), caret_);
    text_.erase(prev, caret_ - prev);
    caret_ = prev;
    invalidate();
    if (on_change) {
        on_change(text_);
    }
}

void TextBox::delete_forward() {
    if (read_only_ || caret_ >= text_.size()) {
        return;
    }
    size_t next = utf8_next_boundary(text_.c_str(), text_.size(), caret_);
    text_.erase(caret_, next - caret_);
    invalidate();
    if (on_change) {
        on_change(text_);
    }
}

Size TextBox::measure(Size available) {
    (void)available;
    int32_t lh = static_cast<int32_t>(14.0f * fonts().text_scale() * 1.4f + 0.5f);
    int32_t h = multiline_ ? ui::max(72, lh * 3 + padding_.vert()) : ui::max(32, lh + padding_.vert());
    measured_size_ = apply_constraints(Size{200, h});
    return measured_size_;
}

void TextBox::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Color bg = !en ? pal.ctrl_disabled : (focused_ ? pal.ctrl_fill : pal.surface_bg);
    gfx::Color border = focused_ ? pal.accent : (hovered_ ? pal.ctrl_border_strong : pal.ctrl_border);

    ctx.fill_rounded_rect(bounds_, pal.radius_ctrl, bg);
    ctx.stroke_rounded_rect(bounds_, pal.radius_ctrl, pal.border_width, border);

    /* Signature Windows 11 bottom accent focus line on text boxes. */
    if (focused_) {
        ctx.fill_rect(gfx::Rect{bounds_.x + 2, bounds_.y + bounds_.h - 2,
                                ui::max(0, bounds_.w - 4), 2},
                      pal.accent);
    }

    gfx::Rect cb = content_bounds();
    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && ctx.push_clip(cb)) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t ty = multiline_ ? cb.y : cb.y + ui::max(0, (cb.h - lh) / 2);

        String display;
        bool showing_placeholder = text_.empty();
        if (showing_placeholder) {
            display = placeholder_;
        } else if (password_) {
            for (size_t i = 0; i < text_.size();) {
                display.append("*");
                i = utf8_next_boundary(text_.c_str(), text_.size(), i);
            }
        } else {
            display = text_;
        }

        if (!display.empty()) {
            gfx::Color tc = !en ? pal.text_disabled
                                : (showing_placeholder ? pal.text_secondary : pal.text_primary);
            ctx.draw_text(*f, cb.x, ty, display.c_str(), tc);
        }

        if (focused_ && !read_only_) {
            int32_t caret_x = cb.x;
            int32_t caret_y = ty;
            if (!showing_placeholder && caret_ > 0) {
                gfx::TextMetrics pm = f->measure_text(display.c_str(), ui::min(caret_, display.size()));
                caret_x = cb.x + phys_to_logical(pm.width, ctx.scale_120());
            }
            ctx.fill_rect(gfx::Rect{caret_x, caret_y, 1, ui::max(12, lh)}, pal.text_primary);
        }
        ctx.pop_clip();
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool TextBox::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        /* Place caret at click x by measuring UTF-8 prefixes. */
        gfx::Rect cb = content_bounds();
        int32_t rel_x = ev.x - cb.x;
        size_t best = 0;
        const gfx::Font *f = fonts().get_style(TextStyle::Body, 120u);
        if (f && !text_.empty()) {
            int32_t prev_w = 0;
            size_t pos = 0;
            while (pos < text_.size()) {
                size_t next = utf8_next_boundary(text_.c_str(), text_.size(), pos);
                int32_t w = f->measure_text(text_.c_str(), next).width;
                if (rel_x < (prev_w + w) / 2) {
                    best = pos;
                    break;
                }
                prev_w = w;
                pos = next;
                best = next;
            }
        }
        caret_ = best;
        invalidate();
        return true;
    }
    return false;
}

bool TextBox::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_LEFT) {
        caret_ = utf8_prev_boundary(text_.c_str(), caret_);
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_RIGHT) {
        caret_ = utf8_next_boundary(text_.c_str(), text_.size(), caret_);
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_HOME) {
        caret_ = 0;
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_END) {
        caret_ = text_.size();
        invalidate();
        return true;
    }
    if (ev.keycode == KEY_BACKSPACE) {
        delete_backward();
        return true;
    }
    if (ev.keycode == KEY_DELETE) {
        delete_forward();
        return true;
    }
    if (ev.keycode == KEY_ENTER || ev.keycode == KEY_KPENTER) {
        if (multiline_) {
            insert_text("\n", 1);
        } else if (on_submit) {
            on_submit(text_);
        }
        return true;
    }
    if (ev.utf8_len > 0) {
        insert_text(ev.utf8, ev.utf8_len);
        return true;
    }
    return false;
}

void TextBox::on_focus_changed(bool) {
    invalidate();
}

void TextBox::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 4. CheckBox ---------------- */

CheckBox::CheckBox(const char *label, CheckState state)
    : label_(label ? label : ""), state_(state), pressed_(false) {
    focusable_ = true;
}

void CheckBox::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
}

void CheckBox::set_state(CheckState state) {
    if (state_ != state) {
        state_ = state;
        invalidate();
        if (on_change) {
            on_change(state_);
        }
    }
}

void CheckBox::toggle() {
    if (!effectively_enabled()) {
        return;
    }
    set_state(state_ == CheckState::Checked ? CheckState::Unchecked : CheckState::Checked);
}

Size CheckBox::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t w = 20 + (label_.empty() ? 0 : 8 + m.width);
    int32_t h = ui::max(24, m.height + 4);
    measured_size_ = apply_constraints(Size{w + padding_.horiz(), h + padding_.vert()});
    return measured_size_;
}

void CheckBox::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    int32_t box_sz = 18;
    gfx::Rect box{cb.x, cb.y + ui::max(0, (cb.h - box_sz) / 2), box_sz, box_sz};

    bool active = (state_ != CheckState::Unchecked);
    gfx::Color bg = active ? (!en ? pal.ctrl_disabled
                                  : (pressed_ ? pal.accent_pressed
                                              : (hovered_ ? pal.accent_hover : pal.accent)))
                           : (!en ? pal.ctrl_disabled
                                  : (pressed_ ? pal.ctrl_pressed
                                              : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill)));
    gfx::Color border = active ? bg : (!en ? pal.divider : pal.ctrl_border_strong);

    ctx.fill_rounded_rect(box, 4, bg);
    ctx.stroke_rounded_rect(box, 4, pal.border_width, border);

    if (state_ == CheckState::Checked) {
        draw_checkmark(ctx, box.x, box.y, box_sz, en ? pal.text_on_accent : pal.text_disabled);
    } else if (state_ == CheckState::Indeterminate) {
        ctx.fill_rect(gfx::Rect{box.x + 4, box.y + box_sz / 2 - 1, box_sz - 8, 2},
                      en ? pal.text_on_accent : pal.text_disabled);
    }

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && !label_.empty()) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t ty = cb.y + ui::max(0, (cb.h - lh) / 2);
        ctx.draw_text(*f, box.x + box_sz + 8, ty, label_.c_str(),
                      en ? pal.text_primary : pal.text_disabled);
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool CheckBox::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was = pressed_;
        pressed_ = false;
        invalidate();
        if (was && pt_in_rect(bounds_, ev.x, ev.y)) {
            toggle();
        }
        return true;
    }
    return false;
}

bool CheckBox::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER) {
        toggle();
        return true;
    }
    return false;
}

void CheckBox::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 5. RadioGroup & RadioButton ---------------- */

void RadioGroup::add(RadioButton *btn) {
    if (!btn) {
        return;
    }
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i] == btn) {
            return;
        }
    }
    buttons_.push_back(btn);
}

void RadioGroup::remove(RadioButton *btn) {
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i] == btn) {
            buttons_.erase(i);
            return;
        }
    }
}

void RadioGroup::select(RadioButton *btn) {
    int32_t sel_idx = -1;
    bool changed = false;
    for (size_t i = 0; i < buttons_.size(); i++) {
        bool want = (buttons_[i] == btn);
        if (want) {
            sel_idx = static_cast<int32_t>(i);
        }
        if (buttons_[i]->selected_ != want) {
            buttons_[i]->selected_ = want;
            buttons_[i]->invalidate();
            if (buttons_[i]->on_change) {
                buttons_[i]->on_change(want);
            }
            changed = true;
        }
    }
    if (changed && on_change) {
        on_change(sel_idx);
    }
}

RadioButton *RadioGroup::selected() const {
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i]->selected_) {
            return buttons_[i];
        }
    }
    return nullptr;
}

int32_t RadioGroup::selected_index() const {
    for (size_t i = 0; i < buttons_.size(); i++) {
        if (buttons_[i]->selected_) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

void RadioGroup::select_offset(int32_t delta) {
    if (buttons_.empty()) {
        return;
    }
    int32_t cur = selected_index();
    int32_t n = static_cast<int32_t>(buttons_.size());
    int32_t next = (cur < 0) ? 0 : ((cur + delta) % n + n) % n;
    for (int32_t step = 0; step < n; step++) {
        RadioButton *cand = buttons_[static_cast<size_t>(next)];
        if (cand->effectively_enabled()) {
            select(cand);
            if (cand->host()) {
                cand->host()->set_focus(cand, true);
            }
            return;
        }
        next = ((next + (delta >= 0 ? 1 : -1)) % n + n) % n;
    }
}

RadioButton::RadioButton(const char *label, RadioGroup *group, bool selected)
    : label_(label ? label : ""), group_(nullptr), selected_(selected), pressed_(false) {
    focusable_ = true;
    if (group) {
        set_group(group);
        if (selected) {
            group_->select(this);
        }
    }
}

RadioButton::~RadioButton() {
    if (group_) {
        group_->remove(this);
        group_ = nullptr;
    }
}

void RadioButton::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
}

void RadioButton::set_group(RadioGroup *group) {
    if (group_ == group) {
        return;
    }
    if (group_) {
        group_->remove(this);
    }
    group_ = group;
    if (group_) {
        group_->add(this);
    }
}

void RadioButton::set_selected(bool selected) {
    if (group_ && selected) {
        group_->select(this);
        return;
    }
    if (selected_ != selected) {
        selected_ = selected;
        invalidate();
        if (on_change) {
            on_change(selected_);
        }
    }
}

Size RadioButton::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t w = 20 + (label_.empty() ? 0 : 8 + m.width);
    int32_t h = ui::max(24, m.height + 4);
    measured_size_ = apply_constraints(Size{w + padding_.horiz(), h + padding_.vert()});
    return measured_size_;
}

void RadioButton::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    int32_t sz = 18;
    gfx::Rect ring{cb.x, cb.y + ui::max(0, (cb.h - sz) / 2), sz, sz};

    if (selected_) {
        gfx::Color acc = !en ? pal.ctrl_disabled
                             : (pressed_ ? pal.accent_pressed
                                         : (hovered_ ? pal.accent_hover : pal.accent));
        ctx.fill_rounded_rect(ring, sz / 2, acc);
        gfx::Rect dot{ring.x + 5, ring.y + 5, sz - 10, sz - 10};
        ctx.fill_rounded_rect(dot, dot.w / 2, en ? pal.text_on_accent : pal.text_disabled);
    } else {
        gfx::Color bg = !en ? pal.ctrl_disabled
                            : (pressed_ ? pal.ctrl_pressed
                                        : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill));
        ctx.fill_rounded_rect(ring, sz / 2, bg);
        ctx.stroke_rounded_rect(ring, sz / 2, pal.border_width,
                                en ? pal.ctrl_border_strong : pal.divider);
    }

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && !label_.empty()) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t ty = cb.y + ui::max(0, (cb.h - lh) / 2);
        ctx.draw_text(*f, ring.x + sz + 8, ty, label_.c_str(),
                      en ? pal.text_primary : pal.text_disabled);
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool RadioButton::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was = pressed_;
        pressed_ = false;
        invalidate();
        if (was && pt_in_rect(bounds_, ev.x, ev.y)) {
            set_selected(true);
        }
        return true;
    }
    return false;
}

bool RadioButton::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER) {
        set_selected(true);
        return true;
    }
    if (group_ && (ev.keycode == KEY_DOWN || ev.keycode == KEY_RIGHT)) {
        group_->select_offset(1);
        return true;
    }
    if (group_ && (ev.keycode == KEY_UP || ev.keycode == KEY_LEFT)) {
        group_->select_offset(-1);
        return true;
    }
    return false;
}

void RadioButton::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 6. ToggleSwitch ---------------- */

ToggleSwitch::ToggleSwitch(const char *label, bool on)
    : label_(label ? label : ""), on_(on), pressed_(false), thumb_t_(on ? 1.0f : 0.0f) {
    focusable_ = true;
}

void ToggleSwitch::set_label(const char *label) {
    label_ = label ? label : "";
    invalidate_layout();
}

void ToggleSwitch::set_on(bool on) {
    if (on_ != on) {
        on_ = on;
        thumb_t_ = on_ ? 1.0f : 0.0f;
        invalidate();
        if (on_change) {
            on_change(on_);
        }
    }
}

void ToggleSwitch::toggle() {
    if (!effectively_enabled()) {
        return;
    }
    set_on(!on_);
}

void ToggleSwitch::set_thumb_progress(float t) {
    thumb_t_ = ui::clamp(t, 0.0f, 1.0f);
    invalidate();
}

Size ToggleSwitch::measure(Size available) {
    (void)available;
    gfx::TextMetrics m = fonts().measure_style(TextStyle::Body, label_.c_str());
    int32_t w = 40 + (label_.empty() ? 0 : 10 + m.width);
    int32_t h = ui::max(24, m.height + 4);
    measured_size_ = apply_constraints(Size{w + padding_.horiz(), h + padding_.vert()});
    return measured_size_;
}

void ToggleSwitch::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    int32_t pw = 40;
    int32_t ph = 20;
    gfx::Rect pill{cb.x, cb.y + ui::max(0, (cb.h - ph) / 2), pw, ph};

    if (on_) {
        gfx::Color acc = !en ? pal.ctrl_disabled
                             : (pressed_ ? pal.accent_pressed
                                         : (hovered_ ? pal.accent_hover : pal.accent));
        ctx.fill_rounded_rect(pill, ph / 2, acc);
    } else {
        gfx::Color bg = !en ? pal.ctrl_disabled
                            : (pressed_ ? pal.ctrl_pressed
                                        : (hovered_ ? pal.ctrl_hover : pal.ctrl_fill));
        ctx.fill_rounded_rect(pill, ph / 2, bg);
        ctx.stroke_rounded_rect(pill, ph / 2, pal.border_width,
                                en ? pal.ctrl_border_strong : pal.divider);
    }

    int32_t thumb_sz = hovered_ ? 14 : 12;
    int32_t x_off = pill.x + (ph - thumb_sz) / 2;
    int32_t x_on = pill.x + pw - thumb_sz - (ph - thumb_sz) / 2;
    int32_t tx = x_off + static_cast<int32_t>(static_cast<float>(x_on - x_off) * thumb_t_ + 0.5f);
    int32_t ty = pill.y + (ph - thumb_sz) / 2;
    gfx::Color thumb_col =
        on_ ? (en ? pal.text_on_accent : pal.text_disabled)
            : (en ? pal.text_secondary : pal.text_disabled);
    ctx.fill_rounded_rect(gfx::Rect{tx, ty, thumb_sz, thumb_sz}, thumb_sz / 2, thumb_col);

    const gfx::Font *f = fonts().get_style(TextStyle::Body, ctx.scale_120());
    if (f && !label_.empty()) {
        int32_t lh = phys_to_logical(f->line_height(), ctx.scale_120());
        int32_t text_y = cb.y + ui::max(0, (cb.h - lh) / 2);
        ctx.draw_text(*f, pill.x + pw + 10, text_y, label_.c_str(),
                      en ? pal.text_primary : pal.text_disabled);
    }

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool ToggleSwitch::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        pressed_ = true;
        invalidate();
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left) {
        bool was = pressed_;
        pressed_ = false;
        invalidate();
        if (was && pt_in_rect(bounds_, ev.x, ev.y)) {
            toggle();
        }
        return true;
    }
    return false;
}

bool ToggleSwitch::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    if (ev.keycode == KEY_SPACE || ev.keycode == KEY_ENTER) {
        toggle();
        return true;
    }
    return false;
}

void ToggleSwitch::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 7. Slider ---------------- */

Slider::Slider(float min_val, float max_val, float value, Orientation orient)
    : min_(min_val), max_(max_val > min_val ? max_val : min_val + 1.0f),
      value_(ui::clamp(value, min_, max_)), step_(1.0f), orient_(orient), dragging_(false) {
    focusable_ = true;
}

void Slider::set_range(float min_val, float max_val) {
    min_ = min_val;
    max_ = max_val > min_val ? max_val : min_val + 1.0f;
    value_ = ui::clamp(value_, min_, max_);
    invalidate();
}

void Slider::set_value(float v) {
    float clamped = ui::clamp(v, min_, max_);
    if (fabsf(clamped - value_) > 1e-5f) {
        value_ = clamped;
        invalidate();
        if (on_change) {
            on_change(value_);
        }
    }
}

void Slider::set_from_pointer(int32_t x, int32_t y) {
    gfx::Rect cb = content_bounds();
    int32_t r = 9;
    float frac = 0.0f;
    if (orient_ == Orientation::Horizontal) {
        int32_t span = ui::max(1, cb.w - r * 2);
        frac = static_cast<float>(x - (cb.x + r)) / static_cast<float>(span);
    } else {
        int32_t span = ui::max(1, cb.h - r * 2);
        frac = 1.0f - static_cast<float>(y - (cb.y + r)) / static_cast<float>(span);
    }
    frac = ui::clamp(frac, 0.0f, 1.0f);
    float raw = min_ + frac * (max_ - min_);
    if (step_ > 0.0f) {
        raw = min_ + floorf((raw - min_) / step_ + 0.5f) * step_;
    }
    set_value(raw);
}

Size Slider::measure(Size available) {
    (void)available;
    Size desired = (orient_ == Orientation::Horizontal) ? Size{180, 24} : Size{24, 140};
    measured_size_ = apply_constraints(
        Size{desired.w + padding_.horiz(), desired.h + padding_.vert()});
    return measured_size_;
}

void Slider::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    bool en = effectively_enabled();
    gfx::Rect cb = content_bounds();
    float frac = (value_ - min_) / (max_ - min_);
    frac = ui::clamp(frac, 0.0f, 1.0f);

    int32_t thumb_r = 9;
    gfx::Color track_bg = en ? pal.ctrl_border : pal.divider;
    gfx::Color fill_col = en ? pal.accent : pal.text_disabled;

    int32_t tx = 0;
    int32_t ty = 0;
    if (orient_ == Orientation::Horizontal) {
        int32_t cy = cb.y + cb.h / 2;
        int32_t x0 = cb.x + thumb_r;
        int32_t span = ui::max(1, cb.w - thumb_r * 2);
        tx = x0 + static_cast<int32_t>(frac * static_cast<float>(span) + 0.5f);
        ty = cy;
        ctx.fill_rounded_rect(gfx::Rect{x0, cy - 2, span, 4}, 2, track_bg);
        ctx.fill_rounded_rect(gfx::Rect{x0, cy - 2, ui::max(0, tx - x0), 4}, 2, fill_col);
    } else {
        int32_t cx = cb.x + cb.w / 2;
        int32_t y0 = cb.y + thumb_r;
        int32_t span = ui::max(1, cb.h - thumb_r * 2);
        tx = cx;
        ty = y0 + static_cast<int32_t>((1.0f - frac) * static_cast<float>(span) + 0.5f);
        ctx.fill_rounded_rect(gfx::Rect{cx - 2, y0, 4, span}, 2, track_bg);
        ctx.fill_rounded_rect(gfx::Rect{cx - 2, ty, 4, ui::max(0, y0 + span - ty)}, 2, fill_col);
    }

    /* Windows 11 double-circle thumb (outer ring + accent center dot). */
    gfx::Rect outer{tx - thumb_r, ty - thumb_r, thumb_r * 2, thumb_r * 2};
    ctx.fill_rounded_rect(outer, thumb_r, pal.ctrl_fill);
    ctx.stroke_rounded_rect(outer, thumb_r, pal.border_width,
                            en ? pal.ctrl_border_strong : pal.divider);
    int32_t inner_r = dragging_ ? 4 : (hovered_ ? 6 : 5);
    ctx.fill_rounded_rect(gfx::Rect{tx - inner_r, ty - inner_r, inner_r * 2, inner_r * 2}, inner_r,
                          fill_col);

    if (focus_visible_) {
        draw_focus_indicator(ctx, bounds_, pal.radius_ctrl);
    }
}

bool Slider::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled()) {
        return false;
    }
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        dragging_ = true;
        set_from_pointer(ev.x, ev.y);
        return true;
    }
    if (ev.kind == PointerEventKind::Motion && dragging_) {
        set_from_pointer(ev.x, ev.y);
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left && dragging_) {
        dragging_ = false;
        invalidate();
        return true;
    }
    return false;
}

bool Slider::on_wheel(const WheelEvent &ev) {
    if (!effectively_enabled() || ev.dy == 0) {
        return false;
    }
    float dir = (ev.dy < 0) ? 1.0f : -1.0f;
    set_value(value_ + dir * step_);
    return true;
}

bool Slider::on_key(const KeyEvent &ev) {
    if (!effectively_enabled() || ev.kind != KeyEventKind::Down) {
        return false;
    }
    float big = ui::max(step_, (max_ - min_) * 0.1f);
    if (ev.keycode == KEY_RIGHT || ev.keycode == KEY_UP) {
        set_value(value_ + step_);
        return true;
    }
    if (ev.keycode == KEY_LEFT || ev.keycode == KEY_DOWN) {
        set_value(value_ - step_);
        return true;
    }
    if (ev.keycode == KEY_PAGEUP) {
        set_value(value_ + big);
        return true;
    }
    if (ev.keycode == KEY_PAGEDOWN) {
        set_value(value_ - big);
        return true;
    }
    if (ev.keycode == KEY_HOME) {
        set_value(min_);
        return true;
    }
    if (ev.keycode == KEY_END) {
        set_value(max_);
        return true;
    }
    return false;
}

void Slider::on_hover_changed(bool) {
    invalidate();
}

/* ---------------- 12. ProgressBar ---------------- */

ProgressBar::ProgressBar(float value, bool indeterminate)
    : value_(ui::clamp(value, 0.0f, 1.0f)), indeterminate_(indeterminate), pulse_phase_(0.0f) {}

void ProgressBar::set_value(float v) {
    float c = ui::clamp(v, 0.0f, 1.0f);
    if (fabsf(c - value_) > 1e-5f) {
        value_ = c;
        invalidate();
    }
}

void ProgressBar::set_indeterminate(bool ind) {
    if (indeterminate_ != ind) {
        indeterminate_ = ind;
        invalidate();
    }
}

void ProgressBar::set_pulse_phase(float phase) {
    pulse_phase_ = phase - floorf(phase);
    invalidate();
}

Size ProgressBar::measure(Size available) {
    (void)available;
    measured_size_ = apply_constraints(Size{180 + padding_.horiz(), 8 + padding_.vert()});
    return measured_size_;
}

void ProgressBar::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    gfx::Rect cb = content_bounds();
    int32_t bar_h = ui::clamp(cb.h, 4, 6);
    int32_t y = cb.y + (cb.h - bar_h) / 2;
    gfx::Rect track{cb.x, y, cb.w, bar_h};
    ctx.fill_rounded_rect(track, bar_h / 2, pal.divider);

    if (indeterminate_) {
        int32_t seg_w = ui::max(24, cb.w / 3);
        int32_t travel = cb.w + seg_w;
        int32_t sx = cb.x - seg_w + static_cast<int32_t>(pulse_phase_ * static_cast<float>(travel));
        gfx::Rect seg = gfx::Rect{sx, y, seg_w, bar_h}.intersect(track);
        if (!seg.empty()) {
            ctx.fill_rounded_rect(seg, bar_h / 2, pal.accent);
        }
    } else if (value_ > 0.0f) {
        int32_t fw = static_cast<int32_t>(static_cast<float>(cb.w) * value_ + 0.5f);
        if (fw > 0) {
            ctx.fill_rounded_rect(gfx::Rect{cb.x, y, ui::min(fw, cb.w), bar_h}, bar_h / 2,
                                  pal.accent);
        }
    }
}

/* ---------------- 13. ScrollBar ---------------- */

ScrollBar::ScrollBar(Orientation orient)
    : orient_(orient), content_(100), viewport_(100), pos_(0), dragging_(false),
      drag_start_mouse_(0), drag_start_pos_(0) {}

void ScrollBar::set_metrics(int32_t content_size, int32_t viewport_size, int32_t scroll_pos) {
    content_ = ui::max(1, content_size);
    viewport_ = ui::max(1, viewport_size);
    pos_ = ui::clamp(scroll_pos, 0, max_pos());
    invalidate();
}

Size ScrollBar::measure(Size available) {
    (void)available;
    Size d = (orient_ == Orientation::Vertical) ? Size{12, 100} : Size{100, 12};
    measured_size_ = apply_constraints(d);
    return measured_size_;
}

gfx::Rect ScrollBar::thumb_rect() const {
    gfx::Rect cb = content_bounds();
    if (cb.empty() || content_ <= 0) {
        return gfx::Rect{0, 0, 0, 0};
    }
    if (orient_ == Orientation::Vertical) {
        int32_t th = ui::clamp(
            static_cast<int32_t>((static_cast<int64_t>(cb.h) * viewport_) / content_), 20, cb.h);
        int32_t travel = ui::max(1, cb.h - th);
        int32_t ty = cb.y + (max_pos() > 0 ? static_cast<int32_t>((static_cast<int64_t>(pos_) * travel) / max_pos()) : 0);
        return gfx::Rect{cb.x + 2, ty, ui::max(4, cb.w - 4), th};
    }
    int32_t tw = ui::clamp(
        static_cast<int32_t>((static_cast<int64_t>(cb.w) * viewport_) / content_), 20, cb.w);
    int32_t travel = ui::max(1, cb.w - tw);
    int32_t tx = cb.x + (max_pos() > 0 ? static_cast<int32_t>((static_cast<int64_t>(pos_) * travel) / max_pos()) : 0);
    return gfx::Rect{tx, cb.y + 2, tw, ui::max(4, cb.h - 4)};
}

void ScrollBar::paint(PaintContext &ctx) {
    const WidgetPalette &pal = active_palette();
    ctx.fill_rounded_rect(bounds_, 4, pal.ctrl_hover);
    gfx::Rect tr = thumb_rect();
    if (!tr.empty()) {
        gfx::Color tc = dragging_ ? pal.text_primary
                                  : (hovered_ ? pal.text_secondary : pal.ctrl_border_strong);
        int32_t rad = ui::min(tr.w, tr.h) / 2;
        ctx.fill_rounded_rect(tr, rad, tc);
    }
}

bool ScrollBar::on_pointer(const PointerEvent &ev) {
    if (!effectively_enabled() || max_pos() <= 0) {
        return false;
    }
    gfx::Rect tr = thumb_rect();
    if (ev.kind == PointerEventKind::Down && ev.button == MouseButton::Left) {
        if (pt_in_rect(tr, ev.x, ev.y)) {
            dragging_ = true;
            drag_start_mouse_ = (orient_ == Orientation::Vertical) ? ev.y : ev.x;
            drag_start_pos_ = pos_;
            invalidate();
            return true;
        }
        int32_t page = ui::max(16, viewport_ - 16);
        bool before = (orient_ == Orientation::Vertical) ? (ev.y < tr.y) : (ev.x < tr.x);
        int32_t next = ui::clamp(pos_ + (before ? -page : page), 0, max_pos());
        if (next != pos_) {
            pos_ = next;
            invalidate();
            if (on_scroll) on_scroll(pos_);
        }
        return true;
    }
    if (ev.kind == PointerEventKind::Motion && dragging_) {
        gfx::Rect cb = content_bounds();
        int32_t travel =
            (orient_ == Orientation::Vertical) ? ui::max(1, cb.h - tr.h) : ui::max(1, cb.w - tr.w);
        int32_t delta = ((orient_ == Orientation::Vertical) ? ev.y : ev.x) - drag_start_mouse_;
        int32_t next = ui::clamp(
            drag_start_pos_ +
                static_cast<int32_t>((static_cast<int64_t>(delta) * max_pos()) / travel),
            0, max_pos());
        if (next != pos_) {
            pos_ = next;
            invalidate();
            if (on_scroll) on_scroll(pos_);
        }
        return true;
    }
    if (ev.kind == PointerEventKind::Up && ev.button == MouseButton::Left && dragging_) {
        dragging_ = false;
        invalidate();
        return true;
    }
    return false;
}

void ScrollBar::on_hover_changed(bool) {
    invalidate();
}

} // namespace ui
