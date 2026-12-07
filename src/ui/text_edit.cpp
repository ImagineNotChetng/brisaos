#include "text_edit.hpp"

#include "text.hpp"

#include <string.h>

namespace ui {

namespace {

constexpr uint64_t UNDO_COALESCE_MS = 600ull;

Clipboard *g_clipboard = nullptr;

enum class CharClass : uint8_t {
    Space = 0,
    Word = 1,
    Punct = 2,
};

CharClass classify_cp(uint32_t cp) {
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r') {
        return CharClass::Space;
    }
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9') ||
        cp == '_' || cp >= 0x80u) {
        return CharClass::Word;
    }
    return CharClass::Punct;
}

} // namespace

/* ---------------- UTF-8 Helpers ---------------- */

size_t utf8_prev(const char *s, size_t pos) {
    if (!s || pos == 0) {
        return 0;
    }
    pos--;
    while (pos > 0 && (static_cast<uint8_t>(s[pos]) & 0xc0u) == 0x80u) {
        pos--;
    }
    return pos;
}

size_t utf8_next(const char *s, size_t len, size_t pos) {
    if (!s || pos >= len) {
        return len;
    }
    pos++;
    while (pos < len && (static_cast<uint8_t>(s[pos]) & 0xc0u) == 0x80u) {
        pos++;
    }
    return pos;
}

size_t utf8_clamp_boundary(const char *s, size_t len, size_t pos) {
    if (!s || len == 0 || pos == 0) {
        return 0;
    }
    if (pos >= len) {
        return len;
    }
    while (pos > 0 && (static_cast<uint8_t>(s[pos]) & 0xc0u) == 0x80u) {
        pos--;
    }
    return pos;
}

size_t utf8_word_left(const char *s, size_t len, size_t pos) {
    if (!s || len == 0 || pos == 0) {
        return 0;
    }
    pos = utf8_clamp_boundary(s, len, pos);
    /* Skip whitespace before the word. */
    while (pos > 0) {
        size_t prev = utf8_prev(s, pos);
        uint32_t cp = 0;
        gfx::utf8_decode(s + prev, pos - prev, &cp);
        if (classify_cp(cp) != CharClass::Space) {
            break;
        }
        pos = prev;
    }
    if (pos == 0) {
        return 0;
    }
    size_t p0 = utf8_prev(s, pos);
    uint32_t cp0 = 0;
    gfx::utf8_decode(s + p0, pos - p0, &cp0);
    CharClass cls = classify_cp(cp0);
    pos = p0;
    while (pos > 0) {
        size_t prev = utf8_prev(s, pos);
        uint32_t cp = 0;
        gfx::utf8_decode(s + prev, pos - prev, &cp);
        if (classify_cp(cp) != cls) {
            break;
        }
        pos = prev;
    }
    return pos;
}

size_t utf8_word_right(const char *s, size_t len, size_t pos) {
    if (!s || pos >= len) {
        return len;
    }
    pos = utf8_clamp_boundary(s, len, pos);
    uint32_t cp0 = 0;
    size_t step0 = gfx::utf8_decode(s + pos, len - pos, &cp0);
    CharClass cls = classify_cp(cp0);
    pos += step0;
    while (pos < len) {
        uint32_t cp = 0;
        size_t step = gfx::utf8_decode(s + pos, len - pos, &cp);
        if (classify_cp(cp) != cls) {
            break;
        }
        pos += step;
    }
    /* Skip trailing spaces if we moved past a non-space token. */
    if (cls != CharClass::Space) {
        while (pos < len) {
            uint32_t cp = 0;
            size_t step = gfx::utf8_decode(s + pos, len - pos, &cp);
            if (classify_cp(cp) != CharClass::Space || cp == '\n') {
                break;
            }
            pos += step;
        }
    }
    return pos;
}

size_t utf8_codepoint_count(const char *s, size_t len) {
    if (!s || len == 0) {
        return 0;
    }
    size_t count = 0;
    size_t pos = 0;
    while (pos < len) {
        pos = utf8_next(s, len, pos);
        count++;
    }
    return count;
}

/* ---------------- Clipboard ---------------- */

void Clipboard::set_text(const char *utf8, size_t len) {
    local_.assign(utf8 ? utf8 : "", utf8 ? len : 0);
    if (ext_setter_) {
        ext_setter_(local_);
    }
}

void Clipboard::set_text(const char *utf8) {
    set_text(utf8, utf8 ? strlen(utf8) : 0);
}

void Clipboard::set_text(const String &s) {
    set_text(s.c_str(), s.size());
}

String Clipboard::text() const {
    if (ext_getter_) {
        return ext_getter_();
    }
    return local_;
}

bool Clipboard::has_text() const {
    return !text().empty();
}

void Clipboard::clear() {
    local_.clear();
    if (ext_setter_) {
        ext_setter_(local_);
    }
}

void Clipboard::set_provider(Callback<String()> getter, Callback<void(const String &)> setter) {
    ext_getter_ = ui::move(getter);
    ext_setter_ = ui::move(setter);
}

Clipboard &clipboard() {
    if (!g_clipboard) {
        g_clipboard = new Clipboard();
    }
    return *g_clipboard;
}

/* ---------------- TextDocument ---------------- */

TextDocument::TextDocument() : caret_(0), anchor_(0) {}

void TextDocument::set_text(const char *utf8, bool reset_history) {
    text_ = utf8 ? utf8 : "";
    caret_ = text_.size();
    anchor_ = caret_;
    ime_.clear();
    if (reset_history) {
        clear_history();
    }
}

String TextDocument::selected_text() const {
    if (!has_selection()) {
        return String();
    }
    return text_.substr(sel_start(), sel_end() - sel_start());
}

void TextDocument::set_caret(size_t pos, bool extend_selection) {
    caret_ = utf8_clamp_boundary(text_.c_str(), text_.size(), pos);
    if (!extend_selection) {
        anchor_ = caret_;
    }
}

void TextDocument::set_selection(size_t anchor, size_t caret) {
    anchor_ = utf8_clamp_boundary(text_.c_str(), text_.size(), anchor);
    caret_ = utf8_clamp_boundary(text_.c_str(), text_.size(), caret);
}

void TextDocument::select_all() {
    anchor_ = 0;
    caret_ = text_.size();
}

void TextDocument::select_word_at(size_t pos) {
    pos = utf8_clamp_boundary(text_.c_str(), text_.size(), pos);
    if (text_.empty()) {
        anchor_ = 0;
        caret_ = 0;
        return;
    }
    if (pos == text_.size()) {
        pos = utf8_prev(text_.c_str(), pos);
    }
    uint32_t cp = 0;
    gfx::utf8_decode(text_.c_str() + pos, text_.size() - pos, &cp);
    CharClass cls = classify_cp(cp);

    size_t start = pos;
    while (start > 0) {
        size_t prev = utf8_prev(text_.c_str(), start);
        uint32_t pcp = 0;
        gfx::utf8_decode(text_.c_str() + prev, start - prev, &pcp);
        if (classify_cp(pcp) != cls) {
            break;
        }
        start = prev;
    }
    size_t end = utf8_next(text_.c_str(), text_.size(), pos);
    while (end < text_.size()) {
        uint32_t ncp = 0;
        size_t step = gfx::utf8_decode(text_.c_str() + end, text_.size() - end, &ncp);
        if (classify_cp(ncp) != cls) {
            break;
        }
        end += step;
    }
    anchor_ = start;
    caret_ = end;
}

void TextDocument::select_line_at(size_t pos) {
    pos = utf8_clamp_boundary(text_.c_str(), text_.size(), pos);
    anchor_ = line_start(pos);
    caret_ = line_end(pos);
}

void TextDocument::clear_selection() {
    anchor_ = caret_;
}

size_t TextDocument::line_start(size_t pos) const {
    pos = utf8_clamp_boundary(text_.c_str(), text_.size(), pos);
    const char *s = text_.c_str();
    while (pos > 0 && s[pos - 1] != '\n') {
        pos--;
    }
    return pos;
}

size_t TextDocument::line_end(size_t pos) const {
    pos = utf8_clamp_boundary(text_.c_str(), text_.size(), pos);
    const char *s = text_.c_str();
    while (pos < text_.size() && s[pos] != '\n') {
        pos++;
    }
    return pos;
}

void TextDocument::line_col_from_offset(size_t pos, size_t *out_line, size_t *out_col_bytes) const {
    pos = utf8_clamp_boundary(text_.c_str(), text_.size(), pos);
    size_t line = 0;
    size_t ls = 0;
    const char *s = text_.c_str();
    for (size_t i = 0; i < pos; i++) {
        if (s[i] == '\n') {
            line++;
            ls = i + 1;
        }
    }
    if (out_line) *out_line = line;
    if (out_col_bytes) *out_col_bytes = pos - ls;
}

void TextDocument::move_left(bool extend, bool word) {
    if (!extend && has_selection() && !word) {
        caret_ = sel_start();
        anchor_ = caret_;
        return;
    }
    size_t next = word ? utf8_word_left(text_.c_str(), text_.size(), caret_)
                       : utf8_prev(text_.c_str(), caret_);
    set_caret(next, extend);
}

void TextDocument::move_right(bool extend, bool word) {
    if (!extend && has_selection() && !word) {
        caret_ = sel_end();
        anchor_ = caret_;
        return;
    }
    size_t next = word ? utf8_word_right(text_.c_str(), text_.size(), caret_)
                       : utf8_next(text_.c_str(), text_.size(), caret_);
    set_caret(next, extend);
}

void TextDocument::move_home(bool extend, bool document_start) {
    set_caret(document_start ? 0 : line_start(caret_), extend);
}

void TextDocument::move_end(bool extend, bool document_end) {
    set_caret(document_end ? text_.size() : line_end(caret_), extend);
}

void TextDocument::move_up(bool extend) {
    size_t ls = line_start(caret_);
    if (ls == 0) {
        set_caret(0, extend);
        return;
    }
    size_t col_cps = utf8_codepoint_count(text_.c_str() + ls, caret_ - ls);
    size_t prev_end = ls - 1;
    size_t prev_start = line_start(prev_end);
    size_t pos = prev_start;
    for (size_t i = 0; i < col_cps && pos < prev_end; i++) {
        pos = utf8_next(text_.c_str(), prev_end, pos);
    }
    set_caret(pos, extend);
}

void TextDocument::move_down(bool extend) {
    size_t ls = line_start(caret_);
    size_t le = line_end(caret_);
    if (le >= text_.size()) {
        set_caret(text_.size(), extend);
        return;
    }
    size_t col_cps = utf8_codepoint_count(text_.c_str() + ls, caret_ - ls);
    size_t next_start = le + 1;
    size_t next_end = line_end(next_start);
    size_t pos = next_start;
    for (size_t i = 0; i < col_cps && pos < next_end; i++) {
        pos = utf8_next(text_.c_str(), next_end, pos);
    }
    set_caret(pos, extend);
}

bool TextDocument::apply_replace(size_t start, size_t end, const char *replacement, size_t rep_len,
                                 OpKind kind) {
    start = utf8_clamp_boundary(text_.c_str(), text_.size(), start);
    end = utf8_clamp_boundary(text_.c_str(), text_.size(), end);
    if (end < start) {
        ui::swap(start, end);
    }
    if (start == end && (!replacement || rep_len == 0)) {
        return false;
    }

    size_t prev_caret = caret_;
    size_t prev_anchor = anchor_;
    String removed = (end > start) ? text_.substr(start, end - start) : String();
    String inserted = (replacement && rep_len > 0) ? String(replacement, rep_len) : String();

    if (end > start) {
        text_.erase(start, end - start);
    }
    if (!inserted.empty()) {
        if (!text_.insert(start, inserted.c_str(), inserted.size())) {
            return false;
        }
    }
    caret_ = start + inserted.size();
    anchor_ = caret_;
    redo_stack_.clear();

    uint64_t now = monotonic_ms();
    bool coalesced = false;
    if (!undo_stack_.empty() && kind != OpKind::Other) {
        EditOp &top = undo_stack_.back();
        if (top.kind == kind && (now - top.time_ms) <= UNDO_COALESCE_MS) {
            if (kind == OpKind::Typing && removed.empty() && top.removed.empty() &&
                start == top.pos + top.inserted.size() && inserted != " " && inserted != "\n") {
                top.inserted.append(inserted);
                top.next_caret = caret_;
                top.next_anchor = anchor_;
                top.time_ms = now;
                coalesced = true;
            } else if (kind == OpKind::Backspace && inserted.empty() && top.inserted.empty() &&
                       end == top.pos) {
                top.removed.insert(0, removed.c_str(), removed.size());
                top.pos = start;
                top.next_caret = caret_;
                top.next_anchor = anchor_;
                top.time_ms = now;
                coalesced = true;
            }
        }
    }

    if (!coalesced) {
        if (undo_stack_.size() >= MAX_UNDO) {
            undo_stack_.erase(0);
        }
        OpKind stored_kind = kind;
        if (kind == OpKind::Typing && (inserted == " " || inserted == "\n")) {
            stored_kind = OpKind::Other;
        }
        EditOp op{start,     ui::move(removed), ui::move(inserted), prev_caret, prev_anchor,
                  caret_,    anchor_,           now,                stored_kind};
        undo_stack_.push_back(ui::move(op));
    }
    return true;
}

bool TextDocument::insert(const char *utf8, size_t len, bool coalescable) {
    if (!utf8 || len == 0) {
        return false;
    }
    ime_.clear();
    OpKind kind =
        (coalescable && !has_selection() && len <= 4) ? OpKind::Typing : OpKind::Other;
    return apply_replace(sel_start(), sel_end(), utf8, len, kind);
}

bool TextDocument::delete_selection() {
    if (!has_selection()) {
        return false;
    }
    ime_.clear();
    return apply_replace(sel_start(), sel_end(), nullptr, 0, OpKind::Other);
}

bool TextDocument::delete_backward(bool word) {
    ime_.clear();
    if (has_selection()) {
        return delete_selection();
    }
    if (caret_ == 0) {
        return false;
    }
    size_t start = word ? utf8_word_left(text_.c_str(), text_.size(), caret_)
                        : utf8_prev(text_.c_str(), caret_);
    return apply_replace(start, caret_, nullptr, 0, word ? OpKind::Other : OpKind::Backspace);
}

bool TextDocument::delete_forward(bool word) {
    ime_.clear();
    if (has_selection()) {
        return delete_selection();
    }
    if (caret_ >= text_.size()) {
        return false;
    }
    size_t end = word ? utf8_word_right(text_.c_str(), text_.size(), caret_)
                      : utf8_next(text_.c_str(), text_.size(), caret_);
    return apply_replace(caret_, end, nullptr, 0, OpKind::Other);
}

bool TextDocument::copy(bool allow_copy) const {
    if (!allow_copy || !has_selection()) {
        return false;
    }
    clipboard().set_text(selected_text());
    return true;
}

bool TextDocument::cut(bool allow_copy) {
    if (!allow_copy || !has_selection()) {
        return false;
    }
    clipboard().set_text(selected_text());
    return delete_selection();
}

bool TextDocument::paste(bool multiline) {
    String clip = clipboard().text();
    if (clip.empty()) {
        return false;
    }
    if (!multiline) {
        /* Strip CR/LF from pasted text in single-line inputs. */
        String clean;
        clean.reserve(clip.size());
        for (size_t i = 0; i < clip.size(); i++) {
            char c = clip[i];
            if (c == '\r' || c == '\n') {
                clean.push_back(' ');
            } else {
                clean.push_back(c);
            }
        }
        return insert(clean.c_str(), clean.size(), false);
    }
    return insert(clip.c_str(), clip.size(), false);
}

bool TextDocument::undo() {
    if (undo_stack_.empty()) {
        return false;
    }
    ime_.clear();
    EditOp op = ui::move(undo_stack_.back());
    undo_stack_.pop_back();

    if (!op.inserted.empty()) {
        text_.erase(op.pos, op.inserted.size());
    }
    if (!op.removed.empty()) {
        text_.insert(op.pos, op.removed.c_str(), op.removed.size());
    }
    caret_ = op.prev_caret;
    anchor_ = op.prev_anchor;

    if (redo_stack_.size() >= MAX_UNDO) {
        redo_stack_.erase(0);
    }
    redo_stack_.push_back(ui::move(op));
    return true;
}

bool TextDocument::redo() {
    if (redo_stack_.empty()) {
        return false;
    }
    ime_.clear();
    EditOp op = ui::move(redo_stack_.back());
    redo_stack_.pop_back();

    if (!op.removed.empty()) {
        text_.erase(op.pos, op.removed.size());
    }
    if (!op.inserted.empty()) {
        text_.insert(op.pos, op.inserted.c_str(), op.inserted.size());
    }
    caret_ = op.next_caret;
    anchor_ = op.next_anchor;

    undo_stack_.push_back(ui::move(op));
    return true;
}

void TextDocument::clear_history() {
    undo_stack_.clear();
    redo_stack_.clear();
}

void TextDocument::set_preedit(const char *utf8, int32_t cursor_begin, int32_t cursor_end) {
    if (!utf8 || *utf8 == '\0') {
        ime_.clear();
        return;
    }
    ime_.preedit = utf8;
    int32_t len = static_cast<int32_t>(ime_.preedit.size());
    ime_.cursor_begin = ui::clamp(cursor_begin, -1, len);
    ime_.cursor_end = ui::clamp(cursor_end, -1, len);
    ime_.active = true;
}

bool TextDocument::commit_ime(const char *utf8) {
    ime_.clear();
    if (!utf8 || *utf8 == '\0') {
        return false;
    }
    return insert(utf8, strlen(utf8), false);
}

void TextDocument::cancel_preedit() {
    ime_.clear();
}

bool TextDocument::delete_surrounding(size_t before_bytes, size_t after_bytes) {
    ime_.clear();
    size_t s = (before_bytes >= caret_) ? 0 : utf8_clamp_boundary(text_.c_str(), text_.size(),
                                                                  caret_ - before_bytes);
    size_t e = (after_bytes >= text_.size() - caret_)
                   ? text_.size()
                   : utf8_clamp_boundary(text_.c_str(), text_.size(), caret_ + after_bytes);
    if (e <= s) {
        return false;
    }
    return apply_replace(s, e, nullptr, 0, OpKind::Other);
}

void TextDocument::surrounding_text(String *out_text, size_t *out_cursor,
                                    size_t *out_anchor) const {
    if (text_.size() <= SURROUNDING_MAX_BYTES) {
        if (out_text) *out_text = text_;
        if (out_cursor) *out_cursor = caret_;
        if (out_anchor) *out_anchor = anchor_;
        return;
    }
    size_t half = SURROUNDING_MAX_BYTES / 2;
    size_t win_start = (caret_ > half) ? caret_ - half : 0;
    win_start = utf8_clamp_boundary(text_.c_str(), text_.size(), win_start);
    size_t win_end = ui::min(text_.size(), win_start + SURROUNDING_MAX_BYTES);
    win_end = utf8_clamp_boundary(text_.c_str(), text_.size(), win_end);
    if (out_text) *out_text = text_.substr(win_start, win_end - win_start);
    if (out_cursor) *out_cursor = ui::clamp(caret_, win_start, win_end) - win_start;
    if (out_anchor) *out_anchor = ui::clamp(anchor_, win_start, win_end) - win_start;
}

} // namespace ui
