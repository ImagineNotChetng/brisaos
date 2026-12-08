#ifndef WINLINUX_DESKTOP_NOTIFY_UI_HPP
#define WINLINUX_DESKTOP_NOTIFY_UI_HPP

#include "base.hpp"
#include "notify_store.hpp"
#include "widget.hpp"

#include <stdint.h>

namespace desktop {

/* Stacked bottom-right Fluent toast cards for active notifications. */
class ToastPopupView : public ui::Widget {
  public:
    static constexpr int32_t TOAST_W = 340;
    static constexpr int32_t CARD_H = 84;
    static constexpr int32_t CARD_GAP = 8;
    static constexpr size_t MAX_VISIBLE = 3;

    ToastPopupView();
    ~ToastPopupView() override;

    void sync_store(const NotificationStore &store);
    size_t visible_count() const { return visible_.size(); }
    ui::Size preferred_size() const;

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(uint32_t id)> on_dismiss_toast;
    ui::Callback<void(uint32_t id)> on_click_toast;

  private:
    gfx::Rect card_rect(size_t i) const;
    gfx::Rect close_rect(gfx::Rect card) const;

    ui::Vec<Notification> visible_;
    int32_t hovered_card_;
    int32_t hovered_close_;
};

/* Windows 11-inspired Notification Center flyout with DND toggle, Clear All, and history list. */
class NotificationCenterView : public ui::Widget {
  public:
    static constexpr int32_t PANEL_W = 360;
    static constexpr int32_t PANEL_H = 468;
    static constexpr int32_t PAD = 16;
    static constexpr int32_t HEADER_H = 48;
    static constexpr int32_t CARD_H = 80;
    static constexpr int32_t CARD_GAP = 8;

    NotificationCenterView();
    ~NotificationCenterView() override;

    void sync_store(const NotificationStore &store);
    size_t item_count() const { return items_.size(); }
    bool dnd() const { return dnd_; }

    ui::Size measure(ui::Size available) override;
    void arrange(gfx::Rect bounds) override;
    void paint(ui::PaintContext &ctx) override;
    bool on_pointer(const ui::PointerEvent &ev) override;
    bool on_wheel(const ui::WheelEvent &ev) override;
    bool on_key(const ui::KeyEvent &ev) override;
    void on_hover_changed(bool hovered) override;

    ui::Callback<void(bool dnd)> on_toggle_dnd;
    ui::Callback<void()> on_clear_all;
    ui::Callback<void(uint32_t id)> on_remove_item;
    ui::Callback<void()> on_request_close;

  private:
    int32_t max_scroll_y() const;
    gfx::Rect item_rect(size_t i) const;
    gfx::Rect item_close_rect(gfx::Rect card) const;

    ui::Vec<Notification> items_; /* newest first */
    bool dnd_;
    int32_t scroll_y_;

    gfx::Rect dnd_btn_rect_;
    gfx::Rect clear_btn_rect_;
    gfx::Rect list_rect_;

    bool hovered_dnd_;
    bool hovered_clear_;
    int32_t hovered_close_;
};

} // namespace desktop

#endif
