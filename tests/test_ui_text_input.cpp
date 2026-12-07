#include "text_edit.hpp"
#include "widgets.hpp"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace {

void send_key(ui::WidgetHost &host, uint32_t keycode, const char *utf8 = nullptr,
              uint32_t mods = ui::MOD_NONE) {
    ui::KeyEvent ev{};
    ev.kind = ui::KeyEventKind::Down;
    ev.keycode = keycode;
    ev.modifiers = mods;
    if (utf8) {
        size_t n = strlen(utf8);
        if (n >= sizeof(ev.utf8)) n = sizeof(ev.utf8) - 1;
        memcpy(ev.utf8, utf8, n);
        ev.utf8[n] = '\0';
        ev.utf8_len = static_cast<uint8_t>(n);
    }
    host.dispatch_key(ev);
}

void test_unicode_navigation_and_selection() {
    ui::TextDocument doc;
    /* Mix of 1-byte ASCII, 2-byte Spanish (ñ, ó), 3-byte Euro (€), and 4-byte emoji (😀). */
    const char *sample = "Hola espa\xc3\xb1ol 10\xe2\x82\xac \xf0\x9f\x98\x80!";
    doc.set_text(sample);
    assert(doc.caret() == strlen(sample));
    assert(!doc.has_selection());

    /* Step backward over '!' (1 byte), then emoji (4 bytes), keeping UTF-8 alignment intact. */
    doc.move_left(false, false);
    assert(doc.caret() == strlen(sample) - 1);
    doc.move_left(true, false); /* Select the 4-byte emoji. */
    assert(doc.selected_text() == "\xf0\x9f\x98\x80");

    /* Replace selection with ASCII text and verify clean boundary. */
    assert(doc.insert("OK", 2, false));
    assert(doc.text() == "Hola espa\xc3\xb1ol 10\xe2\x82\xac OK!");

    /* Word-left navigation skips over "OK!" -> "OK" -> "10€" -> "español". */
    doc.move_end(false, true);
    doc.move_left(false, true); /* before '!' */
    doc.move_left(false, true); /* before "OK" */
    assert(doc.text().substr(doc.caret(), 2) == "OK");

    doc.select_word_at(6); /* Inside "español" */
    assert(doc.selected_text() == "espa\xc3\xb1ol");

    /* Multi-line Up/Down preserves codepoint column across UTF-8 characters. */
    doc.set_text("a\xc3\xb1""c\n12345");
    doc.set_caret(doc.text().size()); /* line 1, col 5 */
    doc.move_up(false);               /* line 0, clamped to end of "añc" */
    assert(doc.caret() == 4);         /* 'a'(1) + 'ñ'(2) + 'c'(1) = 4 bytes */
    doc.set_caret(3);                 /* after 'ñ' (col 2 in codepoints) */
    doc.move_down(false);             /* line 1, col 2 ('1','2' -> before '3') */
    assert(doc.text().substr(doc.caret(), 1) == "3");
}

void test_undo_redo_and_clipboard() {
    ui::clipboard().clear();
    ui::TextDocument doc;

    /* Typing consecutive letters coalesces into a single undo step; spaces split words. */
    assert(doc.insert("H", 1, true));
    assert(doc.insert("i", 1, true));
    assert(doc.insert(" ", 1, true));
    assert(doc.insert("W", 1, true));
    assert(doc.insert("L", 1, true));
    assert(doc.text() == "Hi WL");
    assert(doc.can_undo() && !doc.can_redo());

    assert(doc.undo()); /* Undoes "WL" */
    assert(doc.text() == "Hi ");
    assert(doc.can_redo());

    assert(doc.undo()); /* Undoes " " */
    assert(doc.text() == "Hi");

    assert(doc.redo());
    assert(doc.redo());
    assert(doc.text() == "Hi WL");

    /* New edit clears redo stack. */
    assert(doc.undo());
    assert(doc.can_redo());
    assert(doc.insert("OS", 2, false));
    assert(!doc.can_redo());
    assert(doc.text() == "Hi OS");

    /* Copy, Cut, Paste via ui::Clipboard. */
    doc.select_all();
    assert(doc.copy());
    assert(ui::clipboard().text() == "Hi OS");
    doc.set_selection(3, 5); /* "OS" */
    assert(doc.cut());
    assert(ui::clipboard().text() == "OS");
    assert(doc.text() == "Hi ");
    assert(doc.paste(false));
    assert(doc.text() == "Hi OS");

    /* Single-line paste flattens newlines to spaces. */
    ui::clipboard().set_text("line1\nline2");
    doc.set_text("");
    assert(doc.paste(false));
    assert(doc.text() == "line1 line2");
}

void test_ime_preedit_commit_and_surrounding() {
    ui::WidgetHost host;
    auto *tb = new ui::TextBox("Enter text");
    host.set_root(tb, true);
    host.layout(260, 40);
    host.set_focus(tb, true);

    tb->set_text("Hello ");
    ui::ImeClient *ime = tb;

    /* Set preedit composition without modifying committed text yet. */
    ime->ime_set_preedit("\xe4\xb8\x96\xe7\x95\x8c", 0, 6); /* "世界" */
    assert(tb->text() == "Hello ");
    assert(tb->document().ime().active);
    assert(tb->document().ime().preedit == "\xe4\xb8\x96\xe7\x95\x8c");

    /* Verify surrounding_text and cursor_rect queries. */
    ui::String surr;
    size_t cur = 0, anc = 0;
    ime->ime_surrounding_text(&surr, &cur, &anc);
    assert(surr == "Hello " && cur == 6 && anc == 6);
    gfx::Rect cr = ime->ime_cursor_rect();
    assert(cr.w > 0 && cr.h >= 14 && cr.x > tb->bounds().x);

    /* Render TextBox while IME preedit + selection are active. */
    uint32_t *fb = static_cast<uint32_t *>(calloc(260 * 40, sizeof(uint32_t)));
    assert(fb != nullptr);
    gfx::Canvas canvas(fb, 260, 40);
    host.paint(canvas, canvas.bounds(), 120u);
    free(fb);

    /* Commit composition text and verify it is undoable. */
    ime->ime_commit_text("\xe4\xb8\x96\xe7\x95\x8c");
    assert(!tb->document().ime().active);
    assert(tb->text() == "Hello \xe4\xb8\x96\xe7\x95\x8c");

    /* Delete surrounding text removes "世界" (6 bytes before caret). */
    ime->ime_delete_surrounding(6, 0);
    assert(tb->text() == "Hello ");
    assert(tb->undo());
    assert(tb->text() == "Hello \xe4\xb8\x96\xe7\x95\x8c");
}

void test_textbox_keyboard_and_pointer_selection() {
    ui::WidgetHost host;
    auto *tb = new ui::TextBox("");
    host.set_root(tb, true);
    host.layout(260, 36);
    host.set_focus(tb, true);

    tb->set_text("alpha beta gamma");
    send_key(host, KEY_A, nullptr, ui::MOD_CTRL);
    assert(tb->selected_text() == "alpha beta gamma");
    send_key(host, KEY_C, nullptr, ui::MOD_CTRL);
    assert(ui::clipboard().text() == "alpha beta gamma");

    /* Shift+Left shrinks selection from the right. */
    send_key(host, KEY_END);
    assert(!tb->has_selection());
    send_key(host, KEY_LEFT, nullptr, ui::MOD_CTRL | ui::MOD_SHIFT);
    assert(tb->selected_text() == "gamma");
    send_key(host, KEY_X, nullptr, ui::MOD_CTRL);
    assert(tb->text() == "alpha beta ");
    assert(ui::clipboard().text() == "gamma");

    /* Ctrl+Z undoes Cut, Ctrl+Shift+Z redoes Cut. */
    send_key(host, KEY_Z, nullptr, ui::MOD_CTRL);
    assert(tb->text() == "alpha beta gamma");
    send_key(host, KEY_Z, nullptr, ui::MOD_CTRL | ui::MOD_SHIFT);
    assert(tb->text() == "alpha beta ");
    send_key(host, KEY_V, nullptr, ui::MOD_CTRL);
    assert(tb->text() == "alpha beta gamma");

    /* Double-click selects a word; triple-click selects all. */
    ui::PointerEvent dbl{};
    dbl.kind = ui::PointerEventKind::Down;
    dbl.x = tb->bounds().x + 15;
    dbl.y = tb->bounds().y + 15;
    dbl.button = ui::MouseButton::Left;
    dbl.click_count = 2;
    host.dispatch_pointer(dbl);
    assert(tb->selected_text() == "alpha");

    dbl.click_count = 3;
    host.dispatch_pointer(dbl);
    assert(tb->selected_text() == "alpha beta gamma");

    /* Password TextBox blocks Copy and Cut so secrets never leak to clipboard. */
    ui::clipboard().set_text("safe");
    tb->set_password(true);
    tb->select_all();
    assert(!tb->copy());
    assert(!tb->cut());
    assert(ui::clipboard().text() == "safe");
}

} // namespace

int main() {
    test_unicode_navigation_and_selection();
    test_undo_redo_and_clipboard();
    test_ime_preedit_commit_and_surrounding();
    test_textbox_keyboard_and_pointer_selection();
    printf("[PASS] test_ui_text_input\n");
    return 0;
}
