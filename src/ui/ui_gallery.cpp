#include "a11y.hpp"
#include "animation.hpp"
#include "app.hpp"
#include "font_manager.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "layout.hpp"
#include "theme.hpp"
#include "widgets.hpp"

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

int g_sig_pipe[2] = {-1, -1};

void on_term_signal(int) {
    if (g_sig_pipe[1] >= 0) {
        char b = 1;
        ssize_t r = write(g_sig_pipe[1], &b, 1);
        (void)r;
    }
}

bool parse_hex_color(const char *s, gfx::Color *out) {
    if (!s || !out) {
        return false;
    }
    if (s[0] == '#') {
        s++;
    }
    if (strlen(s) != 6) {
        return false;
    }
    char *end = nullptr;
    unsigned long v = strtoul(s, &end, 16);
    if (!end || *end != '\0') {
        return false;
    }
    *out = gfx::Color::rgb(static_cast<uint8_t>((v >> 16) & 0xFFu),
                           static_cast<uint8_t>((v >> 8) & 0xFFu),
                           static_cast<uint8_t>(v & 0xFFu));
    return true;
}

const char *theme_mode_name(ui::ThemeMode m) {
    switch (m) {
    case ui::ThemeMode::Dark:
        return "dark";
    case ui::ThemeMode::HighContrast:
        return "hc";
    default:
        return "light";
    }
}

struct GalleryOptions {
    ui::ThemeMode theme = ui::ThemeMode::Light;
    bool has_custom_accent = false;
    gfx::Color accent = ui::DEFAULT_ACCENT_LIGHT;
    const char *lang = nullptr;
    float text_scale = 1.0f;
    int32_t width = 780;
    int32_t height = 548;
    bool maximized = false;
    bool show_dialog = false;
    bool no_anim = false;
    bool verbose = false;
};

void usage() {
    printf("Usage: ui-gallery [--theme light|dark|hc] [--lang en|es] [--accent RRGGBB]\n"
           "                  [--text-scale F] [--width W] [--height H] [--maximized]\n"
           "                  [--show-dialog] [--no-anim] [-v]\n");
}

/* Root container painting the Windows 11 Mica backdrop and routing right-click context menu. */
class MicaRoot : public ui::Column {
  public:
    explicit MicaRoot(bool *mica_enabled, ui::Callback<void(int32_t, int32_t)> on_context)
        : mica_enabled_(mica_enabled), on_context_(ui::move(on_context)), last_w_(0), last_h_(0),
          last_scale_120_(120u) {
        set_cross_align(ui::Align::Stretch);
    }

    int32_t last_paint_width() const { return last_w_; }
    int32_t last_paint_height() const { return last_h_; }
    uint32_t last_paint_scale_120() const { return last_scale_120_; }

    void paint(ui::PaintContext &ctx) override {
        const ui::ThemeTokens &th = ui::active_theme();
        gfx::Rect phys = ctx.to_phys_rect(bounds());
        if (mica_enabled_ && *mica_enabled_) {
            ui::draw_mica_backdrop(ctx.canvas(), phys, th);
        } else {
            ctx.fill_rect(bounds(), th.window_bg);
        }
        last_w_ = bounds().w;
        last_h_ = bounds().h;
        last_scale_120_ = ctx.scale_120();
        paint_children(ctx);
    }

    bool on_pointer(const ui::PointerEvent &ev) override {
        if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Right) {
            if (on_context_) {
                on_context_(ev.x, ev.y);
                return true;
            }
        }
        return false;
    }

  private:
    bool *mica_enabled_;
    ui::Callback<void(int32_t, int32_t)> on_context_;
    int32_t last_w_;
    int32_t last_h_;
    uint32_t last_scale_120_;
};

/* Rounded Windows 11 elevated card surface tracking the active theme dynamically. */
class ThemeCard : public ui::Column {
  public:
    ThemeCard() {
        set_padding(ui::Insets::all(10));
        set_gap(7);
        set_cross_align(ui::Align::Stretch);
    }

    void paint(ui::PaintContext &ctx) override {
        const ui::ThemeTokens &th = ui::active_theme();
        ctx.fill_rounded_rect(bounds(), th.radius_card, th.card_bg);
        ctx.stroke_rounded_rect(bounds(), th.radius_card, th.border_width, th.ctrl_border);
        paint_children(ctx);
    }
};

/* Subtle recessed container inside a card (used for ScrollView frame and typography preview). */
class ThemeSubBox : public ui::Column {
  public:
    ThemeSubBox() {
        set_padding(ui::Insets{6, 8, 6, 8});
        set_cross_align(ui::Align::Stretch);
    }

    void paint(ui::PaintContext &ctx) override {
        const ui::ThemeTokens &th = ui::active_theme();
        ctx.fill_rounded_rect(bounds(), th.radius_control, th.card_bg_secondary);
        ctx.stroke_rounded_rect(bounds(), th.radius_control, th.border_width, th.divider);
        paint_children(ctx);
    }
};

/* Compact showcase strip rendering 8 original MIT Fluent-style SVG icons at crisp HiDPI. */
class IconStrip : public ui::Widget {
  public:
    IconStrip() { set_fixed_height(22); }

    void paint(ui::PaintContext &ctx) override {
        static const char *NAMES[] = {"home",     "folder", "file", "search",
                                      "settings", "copy",   "undo", "star"};
        constexpr size_t N = sizeof(NAMES) / sizeof(NAMES[0]);
        const ui::ThemeTokens &th = ui::active_theme();
        gfx::Rect b = bounds();
        if (b.w <= 0 || b.h <= 0) {
            return;
        }
        int32_t icon_sz = 16;
        int32_t slot_w = b.w / static_cast<int32_t>(N);
        int32_t y = b.y + (b.h - icon_sz) / 2;
        for (size_t i = 0; i < N; i++) {
            int32_t x = b.x + static_cast<int32_t>(i) * slot_w + (slot_w - icon_sz) / 2;
            gfx::Color tint = (i == 0 || i == N - 1) ? th.accent : th.text_primary;
            ui::icons().draw(ctx, NAMES[i], x, y, icon_sz, tint);
        }
    }
};

/* 1-px horizontal rule tracking the active theme's divider token. */
class ThemeDivider : public ui::Widget {
  public:
    ThemeDivider() { set_fixed_height(1); }

    void paint(ui::PaintContext &ctx) override {
        ctx.fill_rect(bounds(), ui::active_theme().divider);
    }
};

/* Stateful controller for the WinLinux UI Widget Gallery application. */
struct GalleryState {
    ui::App *app = nullptr;
    ui::Window *win = nullptr;
    ui::WidgetHost host;
    ui::Animator animator;
    GalleryOptions opts;

    /* Persistent interactive state preserved across live theme/language rebuilds. */
    bool mica_enabled = true;
    ui::CheckState sync_state = ui::CheckState::Indeterminate;
    int32_t radio_index = 0;
    bool notif_on = true;
    float slider_val = 68.0f;
    int32_t active_tab = 0;
    int32_t selected_list = 1;
    int32_t hscroll_pos = 70;
    ui::String text_value;
    ui::String status_action;

    /* Owned overlay widgets & non-owning pointers into the active tree. */
    ui::RadioGroup *radio_group = nullptr;
    ui::ContextMenu *ctx_menu = nullptr;
    ui::Dialog *dialog = nullptr;
    MicaRoot *root_panel = nullptr;
    ui::TextBox *textbox = nullptr;
    ui::Label *slider_label = nullptr;
    ui::ProgressBar *progress_det = nullptr;
    ui::Label *status_left = nullptr;
    ui::Label *status_right = nullptr;
    ui::Button *btn_light = nullptr;
    ui::Button *btn_dark = nullptr;
    ui::Button *btn_hc = nullptr;
    ui::ComboBox *theme_combo = nullptr;
    bool syncing_theme_ui = false;
    bool ready_printed = false;

    ~GalleryState() {
        delete dialog;
        delete ctx_menu;
        delete radio_group;
    }

    void update_status_bar() {
        if (!status_left || !status_right) {
            return;
        }
        ui::String count_str = ui::tr_plural("items.one", "items.other", 16);
        ui::String left;
        if (!status_action.empty()) {
            left.append(status_action.c_str());
            left.append("  |  ");
        }
        left.append(count_str.c_str());
        status_left->set_text(left.c_str());

        uint32_t sc = win ? (win->scale_120() * 100u + 60u) / 120u : 100u;
        char rbuf[96];
        snprintf(rbuf, sizeof(rbuf), "%s | %s | %u%%",
                 theme_mode_name(ui::active_theme_mode()), ui::i18n().current_locale(),
                 static_cast<unsigned>(sc));
        status_right->set_text(rbuf);
    }

    void apply_theme_mode(ui::ThemeMode mode) {
        if (mode == ui::ThemeMode::HighContrast) {
            ui::a11y().set_high_contrast(true);
        } else {
            if (ui::a11y().high_contrast()) {
                ui::a11y().set_high_contrast(false);
            }
            if (opts.has_custom_accent) {
                ui::set_theme(mode, opts.accent);
            } else {
                ui::set_theme(mode);
            }
        }

        syncing_theme_ui = true;
        if (btn_light) {
            btn_light->set_variant(mode == ui::ThemeMode::Light ? ui::ButtonVariant::Accent
                                                                : ui::ButtonVariant::Standard);
        }
        if (btn_dark) {
            btn_dark->set_variant(mode == ui::ThemeMode::Dark ? ui::ButtonVariant::Accent
                                                              : ui::ButtonVariant::Standard);
        }
        if (btn_hc) {
            btn_hc->set_variant(mode == ui::ThemeMode::HighContrast ? ui::ButtonVariant::Accent
                                                                    : ui::ButtonVariant::Standard);
        }
        if (theme_combo) {
            int32_t idx = (mode == ui::ThemeMode::Light) ? 0
                          : (mode == ui::ThemeMode::Dark) ? 1
                                                          : 2;
            theme_combo->set_selected_index(idx);
        }
        syncing_theme_ui = false;
        update_status_bar();
        host.invalidate_all();
    }

    void open_dialog() {
        if (!dialog) {
            return;
        }
        dialog->set_title(ui::tr("gallery.dialog.title"));
        dialog->set_message(ui::tr("gallery.dialog.message"));
        dialog->set_buttons(ui::tr("common.apply"), ui::tr("common.cancel"));
        dialog->show(&host);
    }

    void open_context_menu(int32_t x, int32_t y) {
        if (!ctx_menu) {
            return;
        }
        ctx_menu->show_at(&host, x, y);
    }

    void rebuild_context_menu() {
        delete ctx_menu;
        ctx_menu = new ui::ContextMenu();
        ctx_menu->add_item(ui::MenuItem::action(
            ui::tr("edit.cut"),
            [this]() {
                if (textbox) {
                    textbox->cut();
                }
            },
            "Ctrl+X"));
        ctx_menu->add_item(ui::MenuItem::action(
            ui::tr("edit.copy"),
            [this]() {
                if (textbox) {
                    textbox->copy();
                }
            },
            "Ctrl+C"));
        ctx_menu->add_item(ui::MenuItem::action(
            ui::tr("edit.paste"),
            [this]() {
                if (textbox) {
                    textbox->paste();
                }
            },
            "Ctrl+V"));
        ctx_menu->add_item(ui::MenuItem::sep());
        ctx_menu->add_item(ui::MenuItem::action(
            ui::tr("theme.light"), [this]() { apply_theme_mode(ui::ThemeMode::Light); }));
        ctx_menu->add_item(ui::MenuItem::action(
            ui::tr("theme.dark"), [this]() { apply_theme_mode(ui::ThemeMode::Dark); }));
        ctx_menu->add_item(ui::MenuItem::action(
            ui::tr("theme.high_contrast"),
            [this]() { apply_theme_mode(ui::ThemeMode::HighContrast); }));
        ctx_menu->add_item(ui::MenuItem::sep());
        ctx_menu->add_item(
            ui::MenuItem::action(ui::tr("gallery.btn.dialog"), [this]() { open_dialog(); }));
    }

    void switch_locale(const char *lang) {
        if (!lang || strcmp(ui::i18n().current_locale(), lang) == 0) {
            return;
        }
        ui::i18n().set_locale(lang);
        rebuild_ui();
        if (win) {
            win->set_title(ui::tr("gallery.title"));
        }
    }

    void rebuild_ui() {
        if (dialog && dialog->is_open()) {
            dialog->close(ui::DialogResult::Cancel);
        }
        if (ctx_menu && ctx_menu->is_open()) {
            ctx_menu->close();
        }
        if (textbox) {
            text_value = textbox->text();
        }

        delete dialog;
        dialog = new ui::Dialog(ui::tr("gallery.dialog.title"), ui::tr("gallery.dialog.message"));
        dialog->set_buttons(ui::tr("common.apply"), ui::tr("common.cancel"));
        dialog->on_result = [this](ui::DialogResult r) {
            status_action = (r == ui::DialogResult::Primary) ? ui::tr("common.apply")
                                                             : ui::tr("common.cancel");
            update_status_bar();
        };

        /* Reset non-owning pointers before replacing the root tree. */
        textbox = nullptr;
        slider_label = nullptr;
        progress_det = nullptr;
        status_left = nullptr;
        status_right = nullptr;
        btn_light = nullptr;
        btn_dark = nullptr;
        btn_hc = nullptr;
        theme_combo = nullptr;

        auto *new_group = new ui::RadioGroup();
        auto *old_group = radio_group;
        radio_group = new_group;

        auto *root = new MicaRoot(&mica_enabled,
                                  [this](int32_t x, int32_t y) { open_context_menu(x, y); });
        root->set_gap(0);
        root_panel = root;

        /* 1. Top MenuBar */
        auto *menu = new ui::MenuBar();
        int32_t m_file = menu->add_menu(ui::tr("menu.file"));
        menu->add_menu_item(m_file, ui::MenuItem::action(
                                        ui::tr("menu.new"),
                                        [this]() {
                                            status_action = ui::tr("menu.new");
                                            update_status_bar();
                                        },
                                        "Ctrl+N"));
        menu->add_menu_item(m_file, ui::MenuItem::sep());
        menu->add_menu_item(m_file, ui::MenuItem::action(
                                        ui::tr("menu.exit"),
                                        [this]() {
                                            if (app) {
                                                app->quit(0);
                                            }
                                        },
                                        "Alt+F4"));

        int32_t m_edit = menu->add_menu(ui::tr("menu.edit"));
        menu->add_menu_item(m_edit, ui::MenuItem::action(
                                        ui::tr("edit.cut"),
                                        [this]() {
                                            if (textbox) {
                                                textbox->cut();
                                            }
                                        },
                                        "Ctrl+X"));
        menu->add_menu_item(m_edit, ui::MenuItem::action(
                                        ui::tr("edit.copy"),
                                        [this]() {
                                            if (textbox) {
                                                textbox->copy();
                                            }
                                        },
                                        "Ctrl+C"));
        menu->add_menu_item(m_edit, ui::MenuItem::action(
                                        ui::tr("edit.paste"),
                                        [this]() {
                                            if (textbox) {
                                                textbox->paste();
                                            }
                                        },
                                        "Ctrl+V"));
        menu->add_menu_item(m_edit, ui::MenuItem::sep());
        menu->add_menu_item(m_edit, ui::MenuItem::action(
                                        ui::tr("edit.undo"),
                                        [this]() {
                                            if (textbox) {
                                                textbox->undo();
                                            }
                                        },
                                        "Ctrl+Z"));
        menu->add_menu_item(m_edit, ui::MenuItem::action(
                                        ui::tr("edit.redo"),
                                        [this]() {
                                            if (textbox) {
                                                textbox->redo();
                                            }
                                        },
                                        "Ctrl+Y"));

        int32_t m_view = menu->add_menu(ui::tr("menu.view"));
        menu->add_menu_item(m_view, ui::MenuItem::action(ui::tr("theme.light"), [this]() {
                                apply_theme_mode(ui::ThemeMode::Light);
                            }));
        menu->add_menu_item(m_view, ui::MenuItem::action(ui::tr("theme.dark"), [this]() {
                                apply_theme_mode(ui::ThemeMode::Dark);
                            }));
        menu->add_menu_item(m_view, ui::MenuItem::action(ui::tr("theme.high_contrast"), [this]() {
                                apply_theme_mode(ui::ThemeMode::HighContrast);
                            }));
        menu->add_menu_item(m_view, ui::MenuItem::sep());
        menu->add_menu_item(m_view, ui::MenuItem::action(ui::tr("lang.en"),
                                                         [this]() { switch_locale("en"); }));
        menu->add_menu_item(m_view, ui::MenuItem::action(ui::tr("lang.es"),
                                                         [this]() { switch_locale("es"); }));

        int32_t m_help = menu->add_menu(ui::tr("menu.help"));
        menu->add_menu_item(m_help, ui::MenuItem::action(ui::tr("menu.about"),
                                                         [this]() { open_dialog(); }));
        root->add_child(menu);

        /* Main body inside padding */
        auto *body = new ui::Column();
        body->set_flex(1.0f);
        body->set_padding(ui::Insets{8, 12, 8, 12});
        body->set_gap(8);
        body->set_cross_align(ui::Align::Stretch);
        root->add_child(body);

        /* 2. Header Row: title/subtitle on left, quick theme/lang/dialog actions on right */
        auto *header = new ui::Row();
        header->set_cross_align(ui::Align::Center);
        header->set_gap(8);

        auto *title_col = new ui::Column();
        title_col->set_flex(1.0f);
        title_col->set_gap(1);
        title_col->set_cross_align(ui::Align::Stretch);
        auto *lbl_title = new ui::Label(ui::tr("gallery.title"), ui::TextStyle::Title);
        auto *lbl_sub = new ui::Label(ui::tr("gallery.subtitle"), ui::TextStyle::Caption);
        lbl_sub->set_secondary(true);
        title_col->add_child(lbl_title);
        title_col->add_child(lbl_sub);
        header->add_child(title_col);

        auto *toolbar = new ui::Row();
        toolbar->set_gap(6);
        toolbar->set_cross_align(ui::Align::Center);

        ui::ThemeMode cur_mode = ui::active_theme_mode();

        btn_light = new ui::Button(ui::tr("theme.light"), cur_mode == ui::ThemeMode::Light
                                                              ? ui::ButtonVariant::Accent
                                                              : ui::ButtonVariant::Standard);
        btn_light->set_icon_name("sun");
        btn_light->set_padding(ui::Insets{5, 9, 5, 9});
        btn_light->set_fixed_height(30);
        btn_light->on_click = [this]() { apply_theme_mode(ui::ThemeMode::Light); };

        btn_dark = new ui::Button(ui::tr("theme.dark"), cur_mode == ui::ThemeMode::Dark
                                                            ? ui::ButtonVariant::Accent
                                                            : ui::ButtonVariant::Standard);
        btn_dark->set_icon_name("moon");
        btn_dark->set_padding(ui::Insets{5, 9, 5, 9});
        btn_dark->set_fixed_height(30);
        btn_dark->on_click = [this]() { apply_theme_mode(ui::ThemeMode::Dark); };

        btn_hc = new ui::Button("HC", cur_mode == ui::ThemeMode::HighContrast
                                          ? ui::ButtonVariant::Accent
                                          : ui::ButtonVariant::Standard);
        btn_hc->set_icon_name("accessibility");
        btn_hc->set_padding(ui::Insets{5, 8, 5, 8});
        btn_hc->set_fixed_height(30);
        btn_hc->on_click = [this]() { apply_theme_mode(ui::ThemeMode::HighContrast); };

        bool is_es = (strcmp(ui::i18n().current_locale(), "es") == 0);
        auto *btn_lang = new ui::Button(is_es ? "ES" : "EN", ui::ButtonVariant::Standard);
        btn_lang->set_icon_name("globe");
        btn_lang->set_padding(ui::Insets{5, 8, 5, 8});
        btn_lang->set_fixed_height(30);
        btn_lang->on_click = [this, is_es]() { switch_locale(is_es ? "en" : "es"); };

        auto *btn_dlg = new ui::Button(ui::tr("gallery.btn.dialog"), ui::ButtonVariant::Standard);
        btn_dlg->set_icon_name("info");
        btn_dlg->set_padding(ui::Insets{5, 9, 5, 9});
        btn_dlg->set_fixed_height(30);
        btn_dlg->on_click = [this]() { open_dialog(); };

        toolbar->add_child(btn_light);
        toolbar->add_child(btn_dark);
        toolbar->add_child(btn_hc);
        toolbar->add_child(btn_lang);
        toolbar->add_child(btn_dlg);
        header->add_child(toolbar);
        body->add_child(header);

        /* 3. Three-Column Card Grid showcasing all 16 widgets cleanly */
        auto *grid = new ui::Grid();
        grid->set_flex(1.0f);
        grid->set_columns(3);
        grid->add_row(ui::TrackSize::fr(1.0f));
        grid->set_gap(0, 10);
        grid->set_cell_align(ui::Align::Stretch, ui::Align::Stretch);
        body->add_child(grid);

        /* ---- Card 1: Buttons, CheckBoxes, Radios, ToggleSwitch & Typography ---- */
        auto *card1 = new ThemeCard();
        card1->set_grid_cell(0, 0);
        card1->add_child(new ui::Label(ui::tr("gallery.section.buttons"), ui::TextStyle::Subtitle));

        auto *btn_row1 = new ui::Row();
        btn_row1->set_gap(6);
        auto *btn_primary =
            new ui::Button(ui::tr("gallery.btn.primary"), ui::ButtonVariant::Accent);
        btn_primary->set_icon_name("check");
        btn_primary->set_padding(ui::Insets{5, 8, 5, 8});
        btn_primary->set_flex(1.45f);
        btn_primary->on_click = [this]() {
            status_action = ui::tr("gallery.btn.primary");
            update_status_bar();
        };
        auto *btn_subtle = new ui::Button(ui::tr("gallery.btn.subtle"), ui::ButtonVariant::Subtle);
        btn_subtle->set_icon_name("star");
        btn_subtle->set_padding(ui::Insets{5, 6, 5, 6});
        btn_subtle->set_flex(0.85f);
        btn_subtle->on_click = [this]() {
            status_action = ui::tr("gallery.btn.subtle");
            update_status_bar();
        };
        btn_row1->add_child(btn_primary);
        btn_row1->add_child(btn_subtle);
        card1->add_child(btn_row1);

        auto *btn_row2 = new ui::Row();
        btn_row2->set_gap(6);
        auto *btn_std = new ui::Button(ui::tr("gallery.btn.standard"), ui::ButtonVariant::Standard);
        btn_std->set_icon_name("settings");
        btn_std->set_padding(ui::Insets{5, 8, 5, 8});
        btn_std->set_flex(1.0f);
        btn_std->on_click = [this]() {
            status_action = ui::tr("gallery.btn.standard");
            update_status_bar();
        };
        auto *btn_dis = new ui::Button(ui::tr("gallery.btn.disabled"), ui::ButtonVariant::Standard);
        btn_dis->set_padding(ui::Insets{5, 6, 5, 6});
        btn_dis->set_flex(1.0f);
        btn_dis->set_enabled(false);
        btn_row2->add_child(btn_std);
        btn_row2->add_child(btn_dis);
        card1->add_child(btn_row2);

        card1->add_child(new ThemeDivider());

        auto *cb_mica = new ui::CheckBox(
            ui::tr("gallery.checkbox.checked"),
            mica_enabled ? ui::CheckState::Checked : ui::CheckState::Unchecked);
        cb_mica->on_change = [this](ui::CheckState st) {
            mica_enabled = (st == ui::CheckState::Checked);
            host.invalidate_all();
        };
        auto *cb_sync = new ui::CheckBox(ui::tr("gallery.checkbox.indeterminate"), sync_state);
        cb_sync->on_change = [this](ui::CheckState st) { sync_state = st; };
        card1->add_child(cb_mica);
        card1->add_child(cb_sync);

        card1->add_child(new ThemeDivider());

        auto *rb_a = new ui::RadioButton(ui::tr("gallery.radio.a"), radio_group, radio_index == 0);
        auto *rb_b = new ui::RadioButton(ui::tr("gallery.radio.b"), radio_group, radio_index == 1);
        radio_group->on_change = [this](int32_t idx) {
            radio_index = idx;
            status_action = ui::tr(idx == 0 ? "gallery.radio.a" : "gallery.radio.b");
            update_status_bar();
        };
        card1->add_child(rb_a);
        card1->add_child(rb_b);

        card1->add_child(new ThemeDivider());

        auto *toggle = new ui::ToggleSwitch(ui::tr("gallery.toggle.label"), notif_on);
        toggle->on_change = [this, toggle](bool on) {
            notif_on = on;
            animator.start(toggle->thumb_progress(), on ? 1.0f : 0.0f, 150,
                           ui::Ease::FluentDecelerate,
                           [toggle](float v) { toggle->set_thumb_progress(v); });
            status_action = ui::tr(on ? "common.on" : "common.off");
            update_status_bar();
        };
        card1->add_child(toggle);

        /* Typography & Fluent icon strip inside a recessed box at bottom of Card 1 */
        auto *typo_box = new ThemeSubBox();
        typo_box->set_flex(1.0f);
        typo_box->set_gap(4);
        auto *t_strong = new ui::Label("Inter UI - Subtitle 18px", ui::TextStyle::Subtitle);
        auto *t_body = new ui::Label("Body 14px: AaBbCc 12345", ui::TextStyle::Body);
        auto *t_cap = new ui::Label("Caption 12px secondary", ui::TextStyle::Caption);
        t_cap->set_secondary(true);
        typo_box->add_child(t_strong);
        typo_box->add_child(t_body);
        typo_box->add_child(t_cap);
        typo_box->add_child(new ThemeDivider());
        typo_box->add_child(new IconStrip());
        card1->add_child(typo_box);

        grid->add_child(card1);

        /* ---- Card 2: TextBox, Slider, ProgressBar, ComboBox, ScrollView & ScrollBar ---- */
        auto *card2 = new ThemeCard();
        card2->set_grid_cell(0, 1);
        card2->add_child(new ui::Label(ui::tr("gallery.section.inputs"), ui::TextStyle::Subtitle));

        textbox = new ui::TextBox(ui::tr("gallery.textbox.placeholder"), false);
        textbox->set_text(text_value.c_str());
        textbox->on_change = [this](const ui::String &s) { text_value = s; };
        card2->add_child(textbox);

        char vbuf[16];
        snprintf(vbuf, sizeof(vbuf), "%d", static_cast<int>(slider_val + 0.5f));
        ui::String vol_str = ui::tr_fmt("gallery.slider.label", vbuf);
        slider_label = new ui::Label(vol_str.c_str(), ui::TextStyle::Caption);
        slider_label->set_secondary(true);
        card2->add_child(slider_label);

        auto *slider = new ui::Slider(0.0f, 100.0f, slider_val, ui::Orientation::Horizontal);
        slider->set_step(2.0f);
        card2->add_child(slider);

        progress_det = new ui::ProgressBar(slider_val / 100.0f, false);
        card2->add_child(progress_det);

        auto *progress_ind = new ui::ProgressBar(0.0f, true);
        progress_ind->set_pulse_phase(0.35f);
        card2->add_child(progress_ind);

        slider->on_change = [this](float v) {
            slider_val = v;
            char nb[16];
            snprintf(nb, sizeof(nb), "%d", static_cast<int>(v + 0.5f));
            if (slider_label) {
                ui::String ls = ui::tr_fmt("gallery.slider.label", nb);
                slider_label->set_text(ls.c_str());
            }
            if (progress_det) {
                progress_det->set_value(v / 100.0f);
            }
        };

        theme_combo = new ui::ComboBox();
        theme_combo->add_item(ui::tr("theme.light"));
        theme_combo->add_item(ui::tr("theme.dark"));
        theme_combo->add_item(ui::tr("theme.high_contrast"));
        theme_combo->set_selected_index(cur_mode == ui::ThemeMode::Light ? 0
                                        : cur_mode == ui::ThemeMode::Dark ? 1
                                                                          : 2);
        theme_combo->on_change = [this](int32_t idx) {
            if (syncing_theme_ui) {
                return;
            }
            ui::ThemeMode next = (idx == 1) ? ui::ThemeMode::Dark
                                 : (idx == 2) ? ui::ThemeMode::HighContrast
                                              : ui::ThemeMode::Light;
            apply_theme_mode(next);
        };
        card2->add_child(theme_combo);

        auto *sv_frame = new ThemeSubBox();
        sv_frame->set_flex(1.0f);
        sv_frame->set_padding(ui::Insets::all(4));
        auto *scroll = new ui::ScrollView();
        scroll->set_flex(1.0f);
        auto *scroll_content = new ui::Column();
        scroll_content->set_gap(4);
        scroll_content->set_padding(ui::Insets{2, 12, 2, 4});
        scroll_content->set_cross_align(ui::Align::Stretch);
        static const char *SCROLL_ROWS[] = {
            "#1  Wayland SHM double-buffer",
            "#2  HiDPI 100% - 200% scale",
            "#3  Incremental damage rects",
            "#4  Mica & Acrylic surfaces",
            "#5  Keyboard Tab navigation",
            "#6  UTF-8 + HarfBuzz shaping",
            "#7  MIT Fluent SVG icons",
            "#8  Cubic-bezier animations",
            "#9  EN / ES string catalogs",
            "#10 ~0% idle CPU event loop",
            "#11 Modal overlay focus trap",
            "#12 High Contrast AAA theme",
            "#13 Static musl C++17 core",
        };
        for (size_t i = 0; i < sizeof(SCROLL_ROWS) / sizeof(SCROLL_ROWS[0]); i++) {
            auto *row_lbl = new ui::Label(SCROLL_ROWS[i], ui::TextStyle::Caption);
            scroll_content->add_child(row_lbl);
        }
        scroll->add_child(scroll_content);
        sv_frame->add_child(scroll);
        card2->add_child(sv_frame);

        auto *hbar = new ui::ScrollBar(ui::Orientation::Horizontal);
        hbar->set_metrics(400, 140, hscroll_pos);
        hbar->on_scroll = [this](int32_t pos) { hscroll_pos = pos; };
        card2->add_child(hbar);

        grid->add_child(card2);

        /* ---- Card 3: TabView, ListView & TreeView ---- */
        auto *card3 = new ThemeCard();
        card3->set_grid_cell(0, 2);
        card3->add_child(new ui::Label(ui::tr("gallery.section.views"), ui::TextStyle::Subtitle));

        auto *tabs = new ui::TabView();
        tabs->set_fixed_height(96);
        auto *tab_p1 = new ThemeSubBox();
        tab_p1->set_margin(ui::Insets{4, 0, 0, 0});
        auto *tab_l1 = new ui::Label(ui::tr("gallery.tab.content.general"), ui::TextStyle::Caption);
        tab_l1->set_wrap(true);
        tab_p1->add_child(tab_l1);
        auto *tab_p2 = new ThemeSubBox();
        tab_p2->set_margin(ui::Insets{4, 0, 0, 0});
        auto *tab_l2 = new ui::Label(ui::tr("gallery.tab.content.details"), ui::TextStyle::Caption);
        tab_l2->set_wrap(true);
        tab_p2->add_child(tab_l2);
        tabs->add_tab(ui::tr("gallery.tab.general"), tab_p1);
        tabs->add_tab(ui::tr("gallery.tab.details"), tab_p2);
        tabs->set_active_tab(active_tab);
        tabs->on_change = [this](int32_t idx) { active_tab = idx; };
        card3->add_child(tabs);

        auto *list = new ui::ListView();
        list->set_row_height(26);
        list->set_fixed_height(114);
        list->add_item("Home", "home");
        list->add_item(ui::tr("common.settings"), "settings");
        list->add_item(ui::tr("common.search"), "search");
        list->add_item(ui::tr("lang.label"), "globe");
        list->set_selected_index(selected_list);
        list->on_select = [this, list](int32_t idx) {
            selected_list = idx;
            if (idx >= 0 && static_cast<size_t>(idx) < list->item_count()) {
                status_action = ui::tr_fmt("status.selected",
                                           list->item_text(static_cast<size_t>(idx)).c_str(),
                                           "ListView");
                update_status_bar();
            }
        };
        card3->add_child(list);

        auto *tree = new ui::TreeView();
        tree->set_flex(1.0f);
        ui::TreeNode *n_root = tree->add_root("WinLinux", "folder", true);
        ui::TreeNode *n_src = n_root->add_child("src", "folder", true);
        ui::TreeNode *n_ui = n_src->add_child("ui", "file", false);
        n_src->add_child("compositor", "file", false);
        n_root->add_child("docs", "folder", false);
        tree->select_node(n_ui);
        tree->on_select = [this](ui::TreeNode *n) {
            if (n) {
                status_action = ui::tr_fmt("status.selected", n->label.c_str(), "TreeView");
                update_status_bar();
            }
        };
        card3->add_child(tree);

        grid->add_child(card3);

        /* 4. Status Footer Row */
        auto *footer = new ui::Row();
        footer->set_fixed_height(18);
        footer->set_cross_align(ui::Align::Center);
        status_left = new ui::Label("", ui::TextStyle::Caption);
        status_left->set_secondary(true);
        status_left->set_flex(1.0f);
        status_right = new ui::Label("", ui::TextStyle::Caption);
        status_right->set_secondary(true);
        status_right->set_align(gfx::TextAlign::Right);
        footer->add_child(status_left);
        footer->add_child(status_right);
        body->add_child(footer);

        rebuild_context_menu();
        host.set_root(root, true);
        delete old_group;
        update_status_bar();
    }
};

} // namespace

int main(int argc, char **argv) {
    GalleryOptions opts;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            const char *t = argv[++i];
            if (strcmp(t, "light") == 0) {
                opts.theme = ui::ThemeMode::Light;
            } else if (strcmp(t, "dark") == 0) {
                opts.theme = ui::ThemeMode::Dark;
            } else if (strcmp(t, "hc") == 0 || strcmp(t, "high-contrast") == 0) {
                opts.theme = ui::ThemeMode::HighContrast;
            } else {
                fprintf(stderr, "[ERR] ui-gallery: unknown theme '%s'\n", t);
                return 1;
            }
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            opts.lang = argv[++i];
        } else if (strcmp(argv[i], "--accent") == 0 && i + 1 < argc) {
            if (!parse_hex_color(argv[++i], &opts.accent)) {
                fprintf(stderr, "[ERR] ui-gallery: invalid accent hex '%s'\n", argv[i]);
                return 1;
            }
            opts.has_custom_accent = true;
        } else if (strcmp(argv[i], "--text-scale") == 0 && i + 1 < argc) {
            opts.text_scale = static_cast<float>(atof(argv[++i]));
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            opts.width = static_cast<int32_t>(atoi(argv[++i]));
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            opts.height = static_cast<int32_t>(atoi(argv[++i]));
        } else if (strcmp(argv[i], "--maximized") == 0) {
            opts.maximized = true;
        } else if (strcmp(argv[i], "--show-dialog") == 0) {
            opts.show_dialog = true;
        } else if (strcmp(argv[i], "--no-anim") == 0) {
            opts.no_anim = true;
        } else if (strcmp(argv[i], "-v") == 0) {
            opts.verbose = true;
        } else {
            fprintf(stderr, "[ERR] ui-gallery: unknown option '%s'\n", argv[i]);
            usage();
            return 1;
        }
    }

    if (opts.lang) {
        ui::i18n().set_locale(opts.lang);
    }
    if (opts.no_anim) {
        ui::a11y().set_reduced_motion(true);
    }
    if (opts.text_scale != 1.0f) {
        ui::a11y().set_text_scale(opts.text_scale);
    }
    if (opts.theme == ui::ThemeMode::HighContrast) {
        ui::a11y().set_high_contrast(true);
    } else if (opts.has_custom_accent) {
        ui::set_theme(opts.theme, opts.accent);
    } else {
        ui::set_theme(opts.theme);
    }

    ui::App app;
    if (!app.connect()) {
        fprintf(stderr, "[ERR] ui-gallery: failed to connect to Wayland display\n");
        return 1;
    }

    if (pipe2(g_sig_pipe, O_NONBLOCK | O_CLOEXEC) == 0) {
        signal(SIGINT, on_term_signal);
        signal(SIGTERM, on_term_signal);
        app.loop().add_fd(g_sig_pipe[0], POLLIN, [&app](short) {
            char buf[16];
            while (read(g_sig_pipe[0], buf, sizeof(buf)) > 0) {
            }
            app.quit(0);
        });
    }

    ui::WindowOptions wopts;
    wopts.title = ui::tr("gallery.title");
    wopts.app_id = "org.winlinux.gallery";
    wopts.width = opts.width > 320 ? opts.width : 780;
    wopts.height = opts.height > 240 ? opts.height : 548;
    wopts.min_width = 620;
    wopts.min_height = 420;
    wopts.client_side_decorations = false;
    wopts.transparent = false;

    ui::Window *win = app.create_window(wopts);
    if (!win) {
        fprintf(stderr, "[ERR] ui-gallery: failed to create Wayland window\n");
        return 1;
    }

    GalleryState state;
    state.app = &app;
    state.win = win;
    state.opts = opts;
    state.text_value = "WinLinux - Caf\xC3\xA9 2026";
    state.status_action = ui::tr_fmt("status.selected", "ui", "TreeView");
    state.animator.attach_loop(&app.loop());
    state.animator.set_reduced_motion(opts.no_anim);
    state.host.attach_window(win);
    state.rebuild_ui();

    /* Intercept Ctrl+Q and update status bar on window resize/scale changes. */
    win->on_key = [&state, &app](const ui::KeyEvent &ev) {
        if (ev.kind == ui::KeyEventKind::Down && (ev.modifiers & ui::MOD_CTRL) &&
            ev.keycode == KEY_Q) {
            app.quit(0);
            return;
        }
        state.host.dispatch_key(ev);
    };
    win->on_resize = [&state](const ui::ResizeEvent &ev) {
        state.host.layout(ev.width, ev.height);
        state.update_status_bar();
        state.host.invalidate_all();
    };
    win->on_close = [&app]() { app.quit(0); };
    win->on_frame = [&state, win]() {
        if (!state.ready_printed && state.root_panel &&
            (!state.opts.maximized || win->maximized()) &&
            state.root_panel->last_paint_width() == win->width() &&
            state.root_panel->last_paint_height() == win->height() &&
            state.root_panel->last_paint_scale_120() == win->scale_120()) {
            state.ready_printed = true;
            if (state.opts.verbose) {
                uint32_t pct = (win->scale_120() * 100u + 60u) / 120u;
                printf("[READY] ui-gallery theme=%s lang=%s size=%dx%d phys=%dx%d scale=%u%%\n",
                       theme_mode_name(ui::active_theme_mode()), ui::i18n().current_locale(),
                       win->width(), win->height(), win->phys_width(), win->phys_height(),
                       static_cast<unsigned>(pct));
                fflush(stdout);
            }
        }
    };

    if (opts.maximized) {
        win->set_maximized(true);
    }
    if (opts.show_dialog) {
        state.open_dialog();
    }

    int rc = app.run();

    if (opts.verbose) {
        printf("[OK] ui-gallery: exiting (frames=%llu)\n",
               static_cast<unsigned long long>(win->frames_committed()));
        fflush(stdout);
    }

    state.host.attach_window(nullptr);
    app.destroy_window(win);
    if (g_sig_pipe[0] >= 0) {
        close(g_sig_pipe[0]);
        g_sig_pipe[0] = -1;
    }
    if (g_sig_pipe[1] >= 0) {
        close(g_sig_pipe[1]);
        g_sig_pipe[1] = -1;
    }
    return rc;
}
