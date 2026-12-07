#ifndef WINLINUX_UI_A11Y_HPP
#define WINLINUX_UI_A11Y_HPP

#include "base.hpp"
#include "theme.hpp"
#include "widget.hpp"

#include <stdint.h>

namespace ui {

/* Collects all visible, enabled, focusable widgets in depth-first traversal order. */
void collect_focusables(Widget *root, Vec<Widget *> &out);

/* Moves keyboard focus forward or backward (Tab / Shift+Tab) within host, respecting modal traps
 * and scrolling newly focused widgets into view inside ScrollViews.
 */
Widget *move_focus_tab(WidgetHost *host, bool reverse = false);

/* Process-wide accessibility settings: High Contrast mode, text scaling, focus rings, motion. */
class A11yManager {
  public:
    A11yManager();

    void set_high_contrast(bool enabled);
    bool high_contrast() const { return high_contrast_; }

    void set_text_scale(float scale);
    float text_scale() const { return text_scale_; }

    void set_reduced_motion(bool reduced);
    bool reduced_motion() const { return reduced_motion_; }

    void set_always_show_focus_ring(bool always);
    bool always_show_focus_ring() const { return always_show_focus_; }

    void register_host(WidgetHost *host);
    void unregister_host(WidgetHost *host);

    Callback<void()> on_change;

  private:
    void notify_hosts();

    bool high_contrast_;
    ThemeMode saved_mode_;
    float text_scale_;
    bool reduced_motion_;
    bool always_show_focus_;
    Vec<WidgetHost *> hosts_;
};

A11yManager &a11y();

} // namespace ui

#endif
