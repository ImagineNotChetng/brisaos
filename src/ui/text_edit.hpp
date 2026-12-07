#ifndef WINLINUX_UI_TEXT_EDIT_HPP
#define WINLINUX_UI_TEXT_EDIT_HPP

#include "base.hpp"
#include "canvas.hpp"

#include <stddef.h>
#include <stdint.h>

namespace ui {

/* UTF-8 navigation and boundary utilities. */
size_t utf8_prev(const char *s, size_t pos);
size_t utf8_next(const char *s, size_t len, size_t pos);
size_t utf8_clamp_boundary(const char *s, size_t len, size_t pos);
size_t utf8_word_left(const char *s, size_t len, size_t pos);
size_t utf8_word_right(const char *s, size_t len, size_t pos);
size_t utf8_codepoint_count(const char *s, size_t len);

/* Process-wide UTF-8 clipboard with pluggable backend (for future wl_data_device_manager). */
class Clipboard {
  public:
    Clipboard() = default;

    void set_text(const char *utf8, size_t len);
    void set_text(const char *utf8);
    void set_text(const String &s);
    String text() const;
    bool has_text() const;
    void clear();

    /* Optional external clipboard hooks (e.g. Wayland data device in Phase 12.6). */
    void set_provider(Callback<String()> getter, Callback<void(const String &)> setter);

  private:
    String local_;
    Callback<String()> ext_getter_;
    Callback<void(const String &)> ext_setter_;
};

Clipboard &clipboard();

/* IME composition state modeled directly on Wayland zwp_text_input_v3 semantics. */
struct ImeState {
    String preedit;
    int32_t cursor_begin = 0; /* Byte offset inside preedit (< 0 hides caret during composition). */
    int32_t cursor_end = 0;
    bool active = false;

    void clear() {
        preedit.clear();
        cursor_begin = 0;
        cursor_end = 0;
        active = false;
    }
};

/* Abstract IME target interface implemented by TextBox for future zwp_text_input_v3 integration. */
class ImeClient {
  public:
    virtual ~ImeClient() = default;
    virtual void ime_set_preedit(const char *utf8, int32_t cursor_begin, int32_t cursor_end) = 0;
    virtual void ime_commit_text(const char *utf8) = 0;
    virtual void ime_delete_surrounding(size_t before_bytes, size_t after_bytes) = 0;
    virtual void ime_surrounding_text(String *out_text, size_t *out_cursor,
                                      size_t *out_anchor) const = 0;
    virtual gfx::Rect ime_cursor_rect() const = 0;
};

/* Editable UTF-8 text buffer with selection, word/line navigation, undo/redo, clipboard, and IME. */
class TextDocument {
  public:
    static constexpr size_t MAX_UNDO = 128;
    static constexpr size_t SURROUNDING_MAX_BYTES = 4000;

    TextDocument();

    void set_text(const char *utf8, bool reset_history = true);
    const String &text() const { return text_; }
    size_t size() const { return text_.size(); }
    bool empty() const { return text_.empty(); }

    /* Caret and selection (byte offsets, always aligned to UTF-8 codepoint boundaries). */
    size_t caret() const { return caret_; }
    size_t anchor() const { return anchor_; }
    bool has_selection() const { return caret_ != anchor_; }
    size_t sel_start() const { return ui::min(caret_, anchor_); }
    size_t sel_end() const { return ui::max(caret_, anchor_); }
    String selected_text() const;

    void set_caret(size_t pos, bool extend_selection = false);
    void set_selection(size_t anchor, size_t caret);
    void select_all();
    void select_word_at(size_t pos);
    void select_line_at(size_t pos);
    void clear_selection();

    /* Navigation. */
    void move_left(bool extend = false, bool word = false);
    void move_right(bool extend = false, bool word = false);
    void move_home(bool extend = false, bool document_start = false);
    void move_end(bool extend = false, bool document_end = false);
    void move_up(bool extend = false);
    void move_down(bool extend = false);

    /* Line helpers (for multi-line editing). */
    size_t line_start(size_t pos) const;
    size_t line_end(size_t pos) const;
    void line_col_from_offset(size_t pos, size_t *out_line, size_t *out_col_bytes) const;

    /* Editing (returns true if text changed). */
    bool insert(const char *utf8, size_t len, bool coalescable = true);
    bool delete_selection();
    bool delete_backward(bool word = false);
    bool delete_forward(bool word = false);

    /* Clipboard operations. */
    bool copy(bool allow_copy = true) const;
    bool cut(bool allow_copy = true);
    bool paste(bool multiline = true);

    /* Undo / Redo. */
    bool can_undo() const { return !undo_stack_.empty(); }
    bool can_redo() const { return !redo_stack_.empty(); }
    bool undo();
    bool redo();
    void clear_history();

    /* IME composition hooks (zwp_text_input_v3 semantics). */
    const ImeState &ime() const { return ime_; }
    void set_preedit(const char *utf8, int32_t cursor_begin, int32_t cursor_end);
    bool commit_ime(const char *utf8);
    void cancel_preedit();
    bool delete_surrounding(size_t before_bytes, size_t after_bytes);
    void surrounding_text(String *out_text, size_t *out_cursor, size_t *out_anchor) const;

  private:
    enum class OpKind : uint8_t {
        Other = 0,
        Typing = 1,
        Backspace = 2,
    };

    struct EditOp {
        size_t pos;
        String removed;
        String inserted;
        size_t prev_caret;
        size_t prev_anchor;
        size_t next_caret;
        size_t next_anchor;
        uint64_t time_ms;
        OpKind kind;
    };

    bool apply_replace(size_t start, size_t end, const char *replacement, size_t rep_len,
                       OpKind kind);

    String text_;
    size_t caret_;
    size_t anchor_;
    ImeState ime_;
    Vec<EditOp> undo_stack_;
    Vec<EditOp> redo_stack_;
};

} // namespace ui

#endif
