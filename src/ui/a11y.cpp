#include "a11y.hpp"
#include "font_manager.hpp"

namespace ui {

namespace {

A11yManager *g_a11y = nullptr;

} // namespace

void collect_focusables(Widget *root, Vec<Widget *> &out) {
    if (!root || !root->visible() || !root->enabled()) {
        return;
    }
    if (root->focusable()) {
        out.push_back(root);
    }
    const Vec<Widget *> &ch = root->children();
    for (size_t i = 0; i < ch.size(); i++) {
        collect_focusables(ch[i], out);
    }
}

Widget *move_focus_tab(WidgetHost *host, bool reverse) {
    if (!host) {
        return nullptr;
    }
    Widget *scope = host->focus_scope_root();
    if (!scope) {
        return nullptr;
    }

    Vec<Widget *> list;
    collect_focusables(scope, list);
    if (list.empty()) {
        return nullptr;
    }

    Widget *cur = host->focused();
    int32_t idx = -1;
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i] == cur) {
            idx = static_cast<int32_t>(i);
            break;
        }
    }

    int32_t n = static_cast<int32_t>(list.size());
    int32_t next_idx = 0;
    if (idx < 0) {
        next_idx = reverse ? (n - 1) : 0;
    } else {
        next_idx = reverse ? ((idx - 1 + n) % n) : ((idx + 1) % n);
    }

    Widget *target = list[static_cast<size_t>(next_idx)];
    host->set_focus(target, true);

    /* Ensure the newly focused widget is scrolled into view inside any enclosing ScrollView. */
    Widget *anc = target->parent();
    while (anc) {
        anc->ensure_child_visible(target->bounds());
        anc = anc->parent();
    }
    return target;
}

A11yManager::A11yManager()
    : high_contrast_(false), saved_mode_(ThemeMode::Light), text_scale_(1.0f),
      reduced_motion_(false), always_show_focus_(false) {}

void A11yManager::set_high_contrast(bool enabled) {
    if (high_contrast_ == enabled) {
        return;
    }
    if (enabled) {
        ThemeMode cur = active_theme_mode();
        if (cur != ThemeMode::HighContrast) {
            saved_mode_ = cur;
        }
        high_contrast_ = true;
        set_theme(ThemeMode::HighContrast);
    } else {
        high_contrast_ = false;
        set_theme(saved_mode_);
    }
    notify_hosts();
    if (on_change) {
        on_change();
    }
}

void A11yManager::set_text_scale(float scale) {
    float c = ui::clamp(scale, 0.75f, 2.5f);
    if (c == text_scale_) {
        return;
    }
    text_scale_ = c;
    fonts().set_text_scale(text_scale_);
    notify_hosts();
    if (on_change) {
        on_change();
    }
}

void A11yManager::set_reduced_motion(bool reduced) {
    if (reduced_motion_ != reduced) {
        reduced_motion_ = reduced;
        if (on_change) {
            on_change();
        }
    }
}

void A11yManager::set_always_show_focus_ring(bool always) {
    if (always_show_focus_ != always) {
        always_show_focus_ = always;
        notify_hosts();
        if (on_change) {
            on_change();
        }
    }
}

void A11yManager::register_host(WidgetHost *host) {
    if (!host) {
        return;
    }
    for (size_t i = 0; i < hosts_.size(); i++) {
        if (hosts_[i] == host) {
            return;
        }
    }
    hosts_.push_back(host);
}

void A11yManager::unregister_host(WidgetHost *host) {
    for (size_t i = 0; i < hosts_.size(); i++) {
        if (hosts_[i] == host) {
            hosts_.erase(i);
            return;
        }
    }
}

void A11yManager::notify_hosts() {
    for (size_t i = 0; i < hosts_.size(); i++) {
        if (hosts_[i]) {
            hosts_[i]->mark_layout_dirty();
            hosts_[i]->invalidate_all();
        }
    }
}

A11yManager &a11y() {
    if (!g_a11y) {
        g_a11y = new A11yManager();
    }
    return *g_a11y;
}

} // namespace ui
