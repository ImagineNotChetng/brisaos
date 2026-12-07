#ifndef WINLINUX_UI_ANIMATION_HPP
#define WINLINUX_UI_ANIMATION_HPP

#include "base.hpp"
#include "canvas.hpp"
#include "loop.hpp"

#include <stdint.h>

namespace ui {

/* Easing curves shared by native apps, desktop shell, and compositor transitions. */
enum class Ease : uint8_t {
    Linear = 0,
    EaseInCubic = 1,
    EaseOutCubic = 2,
    EaseInOutCubic = 3,
    EaseOutQuint = 4,
    FluentDecelerate = 5, /* Win11 entrance: cubic-bezier(0.0, 0.0, 0.0, 1.0) */
    FluentAccelerate = 6, /* Win11 exit:     cubic-bezier(0.7, 0.0, 1.0, 0.5) */
    FluentStandard = 7,   /* Win11 move:     cubic-bezier(0.8, 0.0, 0.2, 1.0) */
};

/* Evaluates a CSS cubic-bezier(x1, y1, x2, y2) timing curve at progress t in [0..1]. */
float cubic_bezier(float x1, float y1, float x2, float y2, float t);

/* Evaluates a named easing curve at t in [0..1]. */
float ease(Ease kind, float t);

/* Linear interpolation helpers for scalar, color, and rect properties. */
float lerp_f(float a, float b, float t);
gfx::Color lerp_color(gfx::Color a, gfx::Color b, float t);
gfx::Rect lerp_rect(gfx::Rect a, gfx::Rect b, float t);

/* Standard window/overlay transition kinds and sampled visual transforms. */
enum class TransitionKind : uint8_t {
    Open = 0,
    Close = 1,
    Minimize = 2,
    Restore = 3,
};

struct TransitionSample {
    float opacity = 1.0f;
    float scale = 1.0f;
    int32_t offset_y = 0;
};

uint32_t default_transition_ms(TransitionKind kind);
Ease default_transition_ease(TransitionKind kind);

/* Samples opacity, scale, and vertical offset for a transition at eased progress p in [0..1]. */
TransitionSample sample_transition(TransitionKind kind, float eased_p);

/* Drives time-based animations and disarms its timer automatically when idle (~0% CPU). */
class Animator {
  public:
    explicit Animator(EventLoop *loop = nullptr);
    ~Animator();

    Animator(const Animator &) = delete;
    Animator &operator=(const Animator &) = delete;

    void attach_loop(EventLoop *loop);
    void set_reduced_motion(bool reduced) { reduced_motion_ = reduced; }
    bool reduced_motion() const { return reduced_motion_; }

    /* Starts a finite animation from -> to over duration_ms. Returns id > 0 (0 if immediate). */
    uint64_t start(float from, float to, uint32_t duration_ms, Ease kind,
                   Callback<void(float)> on_update, Callback<void()> on_complete = nullptr,
                   uint32_t delay_ms = 0, uint64_t now_ms = 0);

    /* Starts a repeating [0..1) animation (e.g. indeterminate progress indicator). */
    uint64_t start_loop(uint32_t period_ms, Callback<void(float)> on_update, uint64_t now_ms = 0);

    /* Starts a standard Open/Close/Minimize/Restore window or overlay transition. */
    uint64_t start_transition(TransitionKind kind,
                              Callback<void(const TransitionSample &)> on_update,
                              Callback<void()> on_complete = nullptr, uint64_t now_ms = 0);

    bool cancel(uint64_t id);
    void cancel_all();
    size_t active_count() const;

    /* Advances all active animations to now_ms (0 uses monotonic_ms()). */
    void tick(uint64_t now_ms = 0);

  private:
    struct Track {
        uint64_t id;
        float from;
        float to;
        uint64_t start_ms;
        uint32_t duration_ms;
        Ease ease_kind;
        bool looping;
        bool canceled;
        Callback<void(float)> on_update;
        Callback<void()> on_complete;
    };

    void ensure_timer();
    void stop_timer_if_idle();
    void sweep_canceled();

    EventLoop *loop_;
    uint64_t timer_id_;
    uint64_t next_id_;
    bool reduced_motion_;
    bool ticking_;
    Vec<Track> tracks_;
};

} // namespace ui

#endif
