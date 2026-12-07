#include "a11y.hpp"
#include "theme.hpp"
#include "widgets.hpp"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>

namespace {

void press_key(ui::WidgetHost &host, uint32_t keycode, uint32_t mods = ui::MOD_NONE) {
    ui::KeyEvent ev{};
    ev.kind = ui::KeyEventKind::Down;
    ev.keycode = keycode;
    ev.modifiers = mods;
    host.dispatch_key(ev);
}

void test_tab_traversal_and_modal_focus_trap() {
    ui::WidgetHost host;
    auto *col = new ui::Column();
    col->set_padding(ui::Insets::all(10));
    col->set_gap(6);

    auto *lbl = new ui::Label("Non-focusable");
    auto *btn1 = new ui::Button("First");
    auto *disabled = new ui::Button("Disabled");
    disabled->set_enabled(false);
    auto *hidden = new ui::Button("Hidden");
    hidden->set_visible(false);
    auto *tb = new ui::TextBox("Name");
    auto *chk = new ui::CheckBox("Agree");
    auto *sw = new ui::ToggleSwitch("Notify");
    auto *slider = new ui::Slider(0, 10, 5);

    col->add_child(lbl);
    col->add_child(btn1);
    col->add_child(disabled);
    col->add_child(hidden);
    col->add_child(tb);
    col->add_child(chk);
    col->add_child(sw);
    col->add_child(slider);

    host.set_root(col, true);
    host.layout(320, 400);

    /* Tab traverses only visible, enabled focusable widgets and wraps cleanly. */
    press_key(host, KEY_TAB);
    assert(host.focused() == btn1 && btn1->focus_visible());
    press_key(host, KEY_TAB);
    assert(host.focused() == tb && tb->focus_visible());
    press_key(host, KEY_TAB);
    assert(host.focused() == chk);
    press_key(host, KEY_TAB);
    assert(host.focused() == sw);
    press_key(host, KEY_TAB);
    assert(host.focused() == slider);
    press_key(host, KEY_TAB);
    assert(host.focused() == btn1); /* Wrapped around */

    /* Shift+Tab walks backward cleanly. */
    press_key(host, KEY_TAB, ui::MOD_SHIFT);
    assert(host.focused() == slider);

    /* Modal Dialog traps Tab focus inside the dialog's own buttons. */
    ui::Dialog dlg("Delete", "Confirm delete?");
    dlg.set_buttons("Delete", "Cancel");
    dlg.show(&host);
    host.layout(320, 400);

    ui::Widget *first_dlg_btn = host.focused();
    assert(first_dlg_btn != nullptr && first_dlg_btn != btn1 && first_dlg_btn != slider);
    press_key(host, KEY_TAB);
    ui::Widget *second_dlg_btn = host.focused();
    assert(second_dlg_btn != nullptr && second_dlg_btn != first_dlg_btn);
    press_key(host, KEY_TAB);
    assert(host.focused() == first_dlg_btn); /* Stayed strictly trapped inside Dialog */

    press_key(host, KEY_ESC);
    assert(!dlg.is_open());
}

void test_scroll_into_view_on_tab() {
    ui::WidgetHost host;
    auto *sv = new ui::ScrollView();
    auto *col = new ui::Column();
    col->set_gap(8);

    ui::Button *btns[12];
    for (int i = 0; i < 12; i++) {
        btns[i] = new ui::Button(ui::String::format("Item %d", i).c_str());
        col->add_child(btns[i]);
    }
    sv->add_child(col);
    host.set_root(sv, true);
    host.layout(220, 120); /* Viewport fits ~3 buttons; total height ~472 px. */

    assert(sv->scroll_y() == 0);
    for (int i = 0; i < 10; i++) {
        press_key(host, KEY_TAB);
    }
    assert(host.focused() == btns[9]);
    /* ScrollView automatically scrolled down so btns[9] is inside the viewport. */
    assert(sv->scroll_y() > 150);
    assert(btns[9]->bounds().y >= sv->bounds().y);
    assert(btns[9]->bounds().bottom() <= sv->bounds().bottom());
}

void test_focus_ring_high_contrast_and_text_scaling() {
    ui::set_theme(ui::ThemeMode::Dark);
    ui::a11y().set_text_scale(1.0f);

    ui::WidgetHost host;
    host.set_background(ui::active_palette().window_bg);

    auto *col = new ui::Column();
    col->set_padding(ui::Insets::all(16));
    col->set_gap(10);
    auto *lbl = new ui::Label("Accessible Heading", ui::TextStyle::Subtitle);
    auto *btn = new ui::Button("Focus Target");
    auto *tb = new ui::TextBox("Input");
    col->add_child(lbl);
    col->add_child(btn);
    col->add_child(tb);

    host.set_root(col, true);
    host.layout(320, 260);
    int32_t lbl_h_100 = lbl->bounds().h;
    int32_t btn_h_100 = btn->bounds().h;

    /* Render unfocused vs keyboard-focused and verify focus indicator pixels appear outside bounds. */
    uint32_t *fb_unfocused = static_cast<uint32_t *>(calloc(320 * 260, sizeof(uint32_t)));
    uint32_t *fb_focused = static_cast<uint32_t *>(calloc(320 * 260, sizeof(uint32_t)));
    assert(fb_unfocused && fb_focused);

    gfx::Canvas c1(fb_unfocused, 320, 260);
    host.paint(c1, c1.bounds(), 120u);

    host.set_focus(btn, true);
    assert(btn->focus_visible());
    gfx::Canvas c2(fb_focused, 320, 260);
    host.paint(c2, c2.bounds(), 120u);

    int ring_diffs = 0;
    gfx::Rect br = btn->bounds();
    for (int32_t x = br.x - 2; x < br.x + br.w + 2; x++) {
        if (c1.get_pixel(x, br.y - 2) != c2.get_pixel(x, br.y - 2)) {
            ring_diffs++;
        }
    }
    assert(ring_diffs > 20);
    free(fb_unfocused);
    free(fb_focused);

    /* Toggle High Contrast mode ON -> verifies WCAG AAA >= 7:1 and restores Dark when OFF. */
    ui::a11y().set_high_contrast(true);
    assert(ui::a11y().high_contrast());
    assert(ui::active_theme_mode() == ui::ThemeMode::HighContrast);
    assert(ui::contrast_ratio(ui::active_theme().text_primary, ui::active_theme().window_bg) >= 7.0f);
    assert(ui::contrast_ratio(ui::active_theme().focus_outer, ui::active_theme().window_bg) >= 7.0f);
    assert(ui::active_theme().border_width >= 2);
    assert(host.layout_dirty());

    ui::a11y().set_high_contrast(false);
    assert(!ui::a11y().high_contrast());
    assert(ui::active_theme_mode() == ui::ThemeMode::Dark);

    /* Text scaling (100% -> 180%) grows controls cleanly without vertical overlap. */
    ui::a11y().set_text_scale(1.8f);
    assert(host.layout_dirty());
    host.layout(320, 320);
    assert(lbl->bounds().h > lbl_h_100);
    assert(btn->bounds().h > btn_h_100);
    assert(btn->bounds().y >= lbl->bounds().bottom());
    assert(tb->bounds().y >= btn->bounds().bottom());

    /* Reset global state cleanly for subsequent tests. */
    ui::a11y().set_text_scale(1.0f);
    ui::set_theme(ui::ThemeMode::Light);
}

} // namespace

int main() {
    test_tab_traversal_and_modal_focus_trap();
    test_scroll_into_view_on_tab();
    test_focus_ring_high_contrast_and_text_scaling();
    printf("[PASS] test_ui_a11y\n");
    return 0;
}
