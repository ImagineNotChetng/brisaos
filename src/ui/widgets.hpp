#ifndef WINLINUX_UI_WIDGETS_HPP
#define WINLINUX_UI_WIDGETS_HPP

#include "font_manager.hpp"
#include "layout.hpp"
#include "text_edit.hpp"

#include <stdint.h>

namespace ui {

/* Lightweight color palette used by widgets (expanded into full Windows 11 Theme engine in 9.6). */
struct WidgetPalette {
    gfx::Color window_bg = gfx::Color::rgb(243, 243, 243);
    gfx::Color surface_bg = gfx::Color::rgb(251, 251, 251);
    gfx::Color flyout_bg = gfx::Color::rgb(252, 252, 252);
    gfx::Color ctrl_fill = gfx::Color::rgb(255, 255, 255);
    gfx::Color ctrl_hover = gfx::Color::rgb(246, 246, 246);
    gfx::Color ctrl_pressed = gfx::Color::rgb(236, 236, 236);
    gfx::Color ctrl_disabled = gfx::Color::rgb(245, 245, 245);
    gfx::Color ctrl_border = gfx::Color::rgb(209, 209, 209);
    gfx::Color ctrl_border_strong = gfx::Color::rgb(138, 138, 138);
    gfx::Color accent = gfx::Color::rgb(0, 103, 192);
    gfx::Color accent_hover = gfx::Color::rgb(25, 117, 197);
    gfx::Color accent_pressed = gfx::Color::rgb(0, 86, 163);
    gfx::Color text_primary = gfx::Color::rgb(27, 27, 27);
    gfx::Color text_secondary = gfx::Color::rgb(96, 96, 96);
    gfx::Color text_disabled = gfx::Color::rgb(156, 156, 156);
    gfx::Color text_on_accent = gfx::Color::rgb(255, 255, 255);
    gfx::Color divider = gfx::Color::rgb(229, 229, 229);
    gfx::Color selection_bg = gfx::Color::rgba(0, 103, 192, 48);
    gfx::Color scrim = gfx::Color::rgba(0, 0, 0, 96);
    gfx::Color focus_outer = gfx::Color::rgb(27, 27, 27);
    gfx::Color focus_inner = gfx::Color::rgb(255, 255, 255);
    int32_t radius_ctrl = 4;
    int32_t radius_overlay = 8;
    int32_t border_width = 1;
};

/* Returns the active palette used by widgets. */
const WidgetPalette &active_palette();
void set_active_palette(const WidgetPalette &p);

/* Helper: draws a crisp dual-ring keyboard focus indicator when focus_visible is true. */
void draw_focus_indicator(PaintContext &ctx, gfx::Rect r, int32_t radius);

/* 1. Label: single- or multi-line UTF-8 text display. */
class Label : public Widget {
  public:
    explicit Label(const char *text = "", TextStyle style = TextStyle::Body);

    void set_text(const char *text);
    const String &text() const { return text_; }

    void set_style(TextStyle style);
    TextStyle style() const { return style_; }

    void set_align(gfx::TextAlign align);
    void set_wrap(bool wrap);
    void set_secondary(bool secondary);
    void set_color(gfx::Color c);
    void clear_custom_color();

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;

  private:
    String text_;
    TextStyle style_;
    gfx::TextAlign align_;
    bool wrap_;
    bool secondary_;
    bool has_custom_color_;
    gfx::Color custom_color_;
};

/* 2. Button: Standard, Accent (Primary), or Subtle push button. */
enum class ButtonVariant : uint8_t {
    Standard = 0,
    Accent = 1,
    Subtle = 2,
};

class Button : public Widget {
  public:
    explicit Button(const char *label = "", ButtonVariant variant = ButtonVariant::Standard);

    void set_label(const char *label);
    const String &label() const { return label_; }

    void set_variant(ButtonVariant variant);
    ButtonVariant variant() const { return variant_; }

    void set_icon_name(const char *icon_name);
    const String &icon_name() const { return icon_name_; }

    void click();

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void()> on_click;

  private:
    String label_;
    String icon_name_;
    ButtonVariant variant_;
    bool pressed_;
};

/* 3. TextBox: single- or multi-line UTF-8 text box with selection, clipboard, undo, and IME. */
class TextBox : public Widget, public ImeClient {
  public:
    explicit TextBox(const char *placeholder = "", bool multiline = false);

    void set_text(const char *text);
    const String &text() const { return doc_.text(); }
    TextDocument &document() { return doc_; }
    const TextDocument &document() const { return doc_; }

    void set_placeholder(const char *placeholder);
    const String &placeholder() const { return placeholder_; }

    void set_multiline(bool multiline);
    bool multiline() const { return multiline_; }

    void set_password(bool password);
    bool password() const { return password_; }

    void set_read_only(bool read_only);
    bool read_only() const { return read_only_; }

    size_t caret_pos() const { return doc_.caret(); }
    void set_caret_pos(size_t pos);
    bool has_selection() const { return doc_.has_selection(); }
    String selected_text() const { return doc_.selected_text(); }
    void select_all();
    bool copy();
    bool cut();
    bool paste();
    bool undo();
    bool redo();

    /* ImeClient interface (zwp_text_input_v3-ready). */
    void ime_set_preedit(const char *utf8, int32_t cursor_begin, int32_t cursor_end) override;
    void ime_commit_text(const char *utf8) override;
    void ime_delete_surrounding(size_t before_bytes, size_t after_bytes) override;
    void ime_surrounding_text(String *out_text, size_t *out_cursor,
                              size_t *out_anchor) const override;
    gfx::Rect ime_cursor_rect() const override;

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_focus_changed(bool focused) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(const String &)> on_change;
    Callback<void(const String &)> on_submit;

  private:
    size_t offset_from_point(int32_t x, int32_t y) const;
    int32_t measure_prefix_logical(const gfx::Font *f, const char *s, size_t len,
                                   uint32_t scale_120) const;
    void ensure_caret_visible();
    void notify_changed();

    TextDocument doc_;
    String placeholder_;
    int32_t scroll_x_;
    bool multiline_;
    bool password_;
    bool read_only_;
    bool selecting_;
};

/* 4. CheckBox: unchecked, checked, or indeterminate toggle with label. */
enum class CheckState : uint8_t {
    Unchecked = 0,
    Checked = 1,
    Indeterminate = 2,
};

class CheckBox : public Widget {
  public:
    explicit CheckBox(const char *label = "", CheckState state = CheckState::Unchecked);

    void set_label(const char *label);
    const String &label() const { return label_; }

    void set_state(CheckState state);
    CheckState state() const { return state_; }
    bool checked() const { return state_ == CheckState::Checked; }
    void set_checked(bool c) { set_state(c ? CheckState::Checked : CheckState::Unchecked); }
    void toggle();

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(CheckState)> on_change;

  private:
    String label_;
    CheckState state_;
    bool pressed_;
};

/* 5. RadioGroup & RadioButton: mutually exclusive option selector. */
class RadioButton;

class RadioGroup {
  public:
    RadioGroup() = default;
    ~RadioGroup() = default;

    void add(RadioButton *btn);
    void remove(RadioButton *btn);
    void select(RadioButton *btn);
    RadioButton *selected() const;
    int32_t selected_index() const;
    void select_offset(int32_t delta);

    Callback<void(int32_t index)> on_change;

  private:
    Vec<RadioButton *> buttons_;
};

class RadioButton : public Widget {
  public:
    RadioButton(const char *label = "", RadioGroup *group = nullptr, bool selected = false);
    ~RadioButton() override;

    void set_label(const char *label);
    const String &label() const { return label_; }

    void set_selected(bool selected);
    bool selected() const { return selected_; }

    void set_group(RadioGroup *group);
    RadioGroup *group() const { return group_; }

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(bool)> on_change;

  private:
    friend class RadioGroup;

    String label_;
    RadioGroup *group_;
    bool selected_;
    bool pressed_;
};

/* 6. ToggleSwitch: Windows 11 pill toggle switch with optional label. */
class ToggleSwitch : public Widget {
  public:
    explicit ToggleSwitch(const char *label = "", bool on = false);

    void set_label(const char *label);
    const String &label() const { return label_; }

    void set_on(bool on);
    bool is_on() const { return on_; }
    void toggle();

    /* Visual thumb position [0.0..1.0], animated in 9.7. */
    void set_thumb_progress(float t);
    float thumb_progress() const { return thumb_t_; }

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(bool)> on_change;

  private:
    String label_;
    bool on_;
    bool pressed_;
    float thumb_t_;
};

/* 7. Slider: horizontal or vertical numeric range slider. */
enum class Orientation : uint8_t {
    Horizontal = 0,
    Vertical = 1,
};

class Slider : public Widget {
  public:
    Slider(float min_val = 0.0f, float max_val = 100.0f, float value = 50.0f,
           Orientation orient = Orientation::Horizontal);

    void set_range(float min_val, float max_val);
    float min_value() const { return min_; }
    float max_value() const { return max_; }

    void set_step(float step) { step_ = step > 0.0f ? step : 1.0f; }
    float step() const { return step_; }

    void set_value(float v);
    float value() const { return value_; }

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_wheel(const WheelEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(float)> on_change;

  private:
    void set_from_pointer(int32_t x, int32_t y);

    float min_;
    float max_;
    float value_;
    float step_;
    Orientation orient_;
    bool dragging_;
};

/* 12. ProgressBar: determinate [0..1] or indeterminate progress indicator. */
class ProgressBar : public Widget {
  public:
    explicit ProgressBar(float value = 0.0f, bool indeterminate = false);

    void set_value(float v);
    float value() const { return value_; }

    void set_indeterminate(bool ind);
    bool indeterminate() const { return indeterminate_; }

    void set_pulse_phase(float phase);
    float pulse_phase() const { return pulse_phase_; }

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;

  private:
    float value_;
    bool indeterminate_;
    float pulse_phase_;
};

/* 13. ScrollBar: interactive standalone horizontal/vertical scrollbar widget. */
class ScrollBar : public Widget {
  public:
    explicit ScrollBar(Orientation orient = Orientation::Vertical);

    void set_metrics(int32_t content_size, int32_t viewport_size, int32_t scroll_pos);
    int32_t scroll_pos() const { return pos_; }
    int32_t max_pos() const { return ui::max(0, content_ - viewport_); }

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(int32_t)> on_scroll;

  private:
    gfx::Rect thumb_rect() const;

    Orientation orient_;
    int32_t content_;
    int32_t viewport_;
    int32_t pos_;
    bool dragging_;
    int32_t drag_start_mouse_;
    int32_t drag_start_pos_;
};

/* 8. ComboBox: dropdown option selector with overlay popup list. */
class ComboBox : public Widget {
  public:
    ComboBox();
    ~ComboBox() override;

    void add_item(const char *text);
    void clear_items();
    size_t item_count() const { return items_.size(); }
    const String &item(size_t index) const { return items_[index]; }

    void set_selected_index(int32_t index);
    int32_t selected_index() const { return selected_; }
    const char *selected_text() const;

    void open_dropdown();
    void close_dropdown();
    bool is_open() const { return open_; }

    Size measure(Size available) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(int32_t index)> on_change;

  private:
    class DropdownOverlay;

    Vec<String> items_;
    int32_t selected_;
    bool open_;
    DropdownOverlay *overlay_;
};

/* 9. ListView: scrollable selectable list of rows. */
class ListView : public Widget {
  public:
    ListView();

    void add_item(const char *text, const char *icon_name = "");
    void clear_items();
    size_t item_count() const { return items_.size(); }
    const String &item_text(size_t i) const { return items_[i].text; }

    void set_selected_index(int32_t index);
    int32_t selected_index() const { return selected_; }
    void set_row_height(int32_t h);

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_wheel(const WheelEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    Callback<void(int32_t index)> on_select;
    Callback<void(int32_t index)> on_activate;

  private:
    struct Item {
        String text;
        String icon;
    };

    void ensure_visible(int32_t index);

    Vec<Item> items_;
    int32_t selected_;
    int32_t hovered_row_;
    int32_t row_height_;
    int32_t scroll_y_;
};

/* 10. TreeView: hierarchical expandable/collapsible tree widget. */
struct TreeNode {
    String label;
    String icon;
    bool expanded = false;
    Vec<TreeNode *> children;

    explicit TreeNode(const char *text = "", const char *ico = "", bool exp = false)
        : label(text), icon(ico), expanded(exp) {}
    ~TreeNode();

    TreeNode *add_child(const char *text, const char *ico = "", bool exp = false);
};

class TreeView : public Widget {
  public:
    TreeView();
    ~TreeView() override;

    TreeNode *add_root(const char *label, const char *icon = "", bool expanded = false);
    void clear();

    TreeNode *selected_node() const { return selected_; }
    void select_node(TreeNode *node);
    void set_expanded(TreeNode *node, bool expanded);
    size_t visible_row_count() const;

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_wheel(const WheelEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;

    Callback<void(TreeNode *)> on_select;

  private:
    struct FlatRow {
        TreeNode *node;
        int32_t depth;
    };

    void rebuild_flat() const;
    void flatten_node(TreeNode *n, int32_t depth) const;

    Vec<TreeNode *> roots_;
    mutable Vec<FlatRow> flat_;
    mutable bool flat_dirty_;
    TreeNode *selected_;
    int32_t hovered_idx_;
    int32_t row_height_;
    int32_t scroll_y_;
};

/* 11. TabView: Windows 11-style tab strip with switchable content pages. */
class TabView : public Widget {
  public:
    TabView();

    /* Adds a tab page (transfers ownership of content to TabView). Returns tab index. */
    int32_t add_tab(const char *title, Widget *content);
    size_t tab_count() const { return tabs_.size(); }

    void set_active_tab(int32_t index);
    int32_t active_tab() const { return active_; }

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;
    Widget *hit_test(int32_t x, int32_t y) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;

    Callback<void(int32_t index)> on_change;

  private:
    struct TabEntry {
        String title;
        Widget *content;
        gfx::Rect header_rect;
    };

    static constexpr int32_t TAB_BAR_HEIGHT = 36;

    Vec<TabEntry> tabs_;
    int32_t active_;
    int32_t hovered_tab_;
};

/* 14 & 15. Menu items, ContextMenu, and MenuBar. */
struct MenuItem {
    String label;
    String shortcut;
    bool separator = false;
    bool enabled = true;
    Callback<void()> on_trigger;

    static MenuItem action(const char *label, Callback<void()> cb, const char *shortcut = "",
                           bool enabled = true) {
        MenuItem m;
        m.label = label;
        m.shortcut = shortcut;
        m.separator = false;
        m.enabled = enabled;
        m.on_trigger = ui::move(cb);
        return m;
    }

    static MenuItem sep() {
        MenuItem m;
        m.separator = true;
        m.enabled = false;
        return m;
    }
};

class ContextMenu : public Widget {
  public:
    ContextMenu();
    ~ContextMenu() override;

    void add_item(MenuItem item);
    void clear_items();
    size_t item_count() const { return items_.size(); }

    /* Displays this context menu anchored at (x, y) on host. */
    void show_at(WidgetHost *host, int32_t x, int32_t y);
    void close();
    bool is_open() const { return open_; }

    int32_t hovered_index() const { return hovered_idx_; }
    void trigger_item(int32_t index);

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;
    Widget *hit_test(int32_t x, int32_t y) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;

    Callback<void()> on_close;

  private:
    gfx::Rect compute_panel_rect(int32_t host_w, int32_t host_h) const;
    int32_t item_at_point(int32_t x, int32_t y) const;
    void move_highlight(int32_t delta);

    Vec<MenuItem> items_;
    WidgetHost *open_host_;
    int32_t anchor_x_;
    int32_t anchor_y_;
    gfx::Rect panel_rect_;
    int32_t hovered_idx_;
    bool open_;
};

class MenuBar : public Widget {
  public:
    MenuBar();
    ~MenuBar() override;

    int32_t add_menu(const char *title);
    void add_menu_item(int32_t menu_index, MenuItem item);
    void open_menu(int32_t menu_index);
    void close_menu();
    int32_t open_menu_index() const { return open_idx_; }

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;

  private:
    struct TopMenu {
        String title;
        ContextMenu *popup;
        gfx::Rect rect;
    };

    static constexpr int32_t BAR_HEIGHT = 30;

    Vec<TopMenu> menus_;
    int32_t hovered_idx_;
    int32_t open_idx_;
};

/* 16. Dialog: modal overlay dialog with title, body text/widget, and action buttons. */
enum class DialogResult : uint8_t {
    None = 0,
    Primary = 1,
    Secondary = 2,
    Cancel = 3,
};

class Dialog : public Widget {
  public:
    explicit Dialog(const char *title = "", const char *message = "");
    ~Dialog() override;

    void set_title(const char *title);
    void set_message(const char *message);
    void set_buttons(const char *primary_label, const char *secondary_label = nullptr);
    void set_content(Widget *custom_body);

    void show(WidgetHost *host);
    void close(DialogResult result = DialogResult::Cancel);
    bool is_open() const { return open_; }
    DialogResult last_result() const { return last_result_; }

    Size measure(Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(PaintContext &ctx) override;
    Widget *hit_test(int32_t x, int32_t y) override;
    bool on_pointer(const PointerEvent &ev) override;
    bool on_key(const KeyEvent &ev) override;

    Callback<void(DialogResult)> on_result;

  private:
    String title_;
    String message_;
    String primary_label_;
    String secondary_label_;
    Widget *custom_body_;
    Button *primary_btn_;
    Button *secondary_btn_;
    WidgetHost *open_host_;
    gfx::Rect card_rect_;
    bool open_;
    DialogResult last_result_;
};

} // namespace ui

#endif
