#include "animation.hpp"

#include <math.h>

namespace ui {

namespace {

constexpr uint32_t ANIM_TICK_MS = 16u; /* ~60 Hz */

float bezier_sample(float p1, float p2, float u) {
    float inv = 1.0f - u;
    return 3.0f * inv * inv * u * p1 + 3.0f * inv * u * u * p2 + u * u * u;
}

float bezier_deriv(float p1, float p2, float u) {
    float inv = 1.0f - u;
    return 3.0f * inv * inv * p1 + 6.0f * inv * u * (p2 - p1) + 3.0f * u * u * (1.0f - p2);
}

uint8_t lerp_u8(uint8_t a, uint8_t b, float t) {
    float v = static_cast<float>(a) + (static_cast<float>(b) - static_cast<float>(a)) * t;
    if (v <= 0.0f) return 0;
    if (v >= 255.0f) return 255;
    return static_cast<uint8_t>(v + 0.5f);
}

} // namespace

float cubic_bezier(float x1, float y1, float x2, float y2, float t) {
    if (t <= 0.0f) {
        return 0.0f;
    }
    if (t >= 1.0f) {
        return 1.0f;
    }
    /* Solve bezier_x(u) = t with Newton-Raphson falling back to bisection. */
    float lo = 0.0f;
    float hi = 1.0f;
    float u = t;
    for (int i = 0; i < 8; i++) {
        float x = bezier_sample(x1, x2, u) - t;
        if (fabsf(x) < 1e-5f) {
            break;
        }
        if (x < 0.0f) {
            lo = u;
        } else {
            hi = u;
        }
        float d = bezier_deriv(x1, x2, u);
        if (fabsf(d) > 1e-5f) {
            float next = u - x / d;
            if (next > lo && next < hi) {
                u = next;
                continue;
            }
        }
        u = 0.5f * (lo + hi);
    }
    return bezier_sample(y1, y2, u);
}

float ease(Ease kind, float t) {
    t = ui::clamp(t, 0.0f, 1.0f);
    switch (kind) {
    case Ease::Linear:
        return t;
    case Ease::EaseInCubic:
        return t * t * t;
    case Ease::EaseOutCubic: {
        float inv = 1.0f - t;
        return 1.0f - inv * inv * inv;
    }
    case Ease::EaseInOutCubic:
        return (t < 0.5f) ? (4.0f * t * t * t)
                          : (1.0f - ((-2.0f * t + 2.0f) * (-2.0f * t + 2.0f) * (-2.0f * t + 2.0f)) /
                                        2.0f);
    case Ease::EaseOutQuint: {
        float inv = 1.0f - t;
        return 1.0f - inv * inv * inv * inv * inv;
    }
    case Ease::FluentDecelerate:
        return cubic_bezier(0.0f, 0.0f, 0.0f, 1.0f, t);
    case Ease::FluentAccelerate:
        return cubic_bezier(0.7f, 0.0f, 1.0f, 0.5f, t);
    case Ease::FluentStandard:
        return cubic_bezier(0.8f, 0.0f, 0.2f, 1.0f, t);
    default:
        return t;
    }
}

float lerp_f(float a, float b, float t) {
    return a + (b - a) * t;
}

gfx::Color lerp_color(gfx::Color a, gfx::Color b, float t) {
    t = ui::clamp(t, 0.0f, 1.0f);
    return gfx::Color::rgba(lerp_u8(a.r, b.r, t), lerp_u8(a.g, b.g, t), lerp_u8(a.b, b.b, t),
                            lerp_u8(a.a, b.a, t));
}

gfx::Rect lerp_rect(gfx::Rect a, gfx::Rect b, float t) {
    int32_t x = static_cast<int32_t>(lerp_f(static_cast<float>(a.x), static_cast<float>(b.x), t) +
                                     0.5f);
    int32_t y = static_cast<int32_t>(lerp_f(static_cast<float>(a.y), static_cast<float>(b.y), t) +
                                     0.5f);
    int32_t w = static_cast<int32_t>(lerp_f(static_cast<float>(a.w), static_cast<float>(b.w), t) +
                                     0.5f);
    int32_t h = static_cast<int32_t>(lerp_f(static_cast<float>(a.h), static_cast<float>(b.h), t) +
                                     0.5f);
    return gfx::Rect{x, y, ui::max(0, w), ui::max(0, h)};
}

uint32_t default_transition_ms(TransitionKind kind) {
    switch (kind) {
    case TransitionKind::Open:
        return 180u;
    case TransitionKind::Close:
        return 120u;
    case TransitionKind::Minimize:
        return 160u;
    case TransitionKind::Restore:
        return 180u;
    default:
        return 160u;
    }
}

Ease default_transition_ease(TransitionKind kind) {
    switch (kind) {
    case TransitionKind::Open:
    case TransitionKind::Restore:
        return Ease::FluentDecelerate;
    case TransitionKind::Close:
    case TransitionKind::Minimize:
        return Ease::FluentAccelerate;
    default:
        return Ease::FluentStandard;
    }
}

TransitionSample sample_transition(TransitionKind kind, float eased_p) {
    float p = ui::clamp(eased_p, 0.0f, 1.0f);
    TransitionSample s;
    switch (kind) {
    case TransitionKind::Open:
        s.opacity = lerp_f(0.0f, 1.0f, p);
        s.scale = lerp_f(0.94f, 1.0f, p);
        s.offset_y = static_cast<int32_t>(lerp_f(10.0f, 0.0f, p) + 0.5f);
        break;
    case TransitionKind::Close:
        s.opacity = lerp_f(1.0f, 0.0f, p);
        s.scale = lerp_f(1.0f, 0.94f, p);
        s.offset_y = static_cast<int32_t>(lerp_f(0.0f, 8.0f, p) + 0.5f);
        break;
    case TransitionKind::Minimize:
        s.opacity = lerp_f(1.0f, 0.0f, p);
        s.scale = lerp_f(1.0f, 0.85f, p);
        s.offset_y = static_cast<int32_t>(lerp_f(0.0f, 48.0f, p) + 0.5f);
        break;
    case TransitionKind::Restore:
        s.opacity = lerp_f(0.0f, 1.0f, p);
        s.scale = lerp_f(0.85f, 1.0f, p);
        s.offset_y = static_cast<int32_t>(lerp_f(48.0f, 0.0f, p) + 0.5f);
        break;
    }
    return s;
}

/* ---------------- Animator ---------------- */

Animator::Animator(EventLoop *loop)
    : loop_(loop), timer_id_(0), next_id_(1), reduced_motion_(false), ticking_(false) {}

Animator::~Animator() {
    cancel_all();
}

void Animator::attach_loop(EventLoop *loop) {
    if (loop_ == loop) {
        return;
    }
    if (loop_ && timer_id_ != 0) {
        loop_->cancel_timer(timer_id_);
        timer_id_ = 0;
    }
    loop_ = loop;
    if (active_count() > 0) {
        ensure_timer();
    }
}

void Animator::ensure_timer() {
    if (!loop_ || timer_id_ != 0) {
        return;
    }
    timer_id_ = loop_->add_timer(ANIM_TICK_MS, ANIM_TICK_MS, [this]() { tick(0); });
}

void Animator::stop_timer_if_idle() {
    if (loop_ && timer_id_ != 0 && active_count() == 0) {
        loop_->cancel_timer(timer_id_);
        timer_id_ = 0;
    }
}

uint64_t Animator::start(float from, float to, uint32_t duration_ms, Ease kind,
                         Callback<void(float)> on_update, Callback<void()> on_complete,
                         uint32_t delay_ms, uint64_t now_ms) {
    if (reduced_motion_ || duration_ms == 0) {
        if (on_update) {
            on_update(to);
        }
        if (on_complete) {
            on_complete();
        }
        return 0;
    }
    uint64_t base_ms = (now_ms > 0) ? now_ms : monotonic_ms();
    Track tr;
    tr.id = next_id_++;
    tr.from = from;
    tr.to = to;
    tr.start_ms = base_ms + delay_ms;
    tr.duration_ms = duration_ms;
    tr.ease_kind = kind;
    tr.looping = false;
    tr.canceled = false;
    tr.on_update = ui::move(on_update);
    tr.on_complete = ui::move(on_complete);
    uint64_t id = tr.id;
    if (!tracks_.push_back(ui::move(tr))) {
        return 0;
    }
    ensure_timer();
    return id;
}

uint64_t Animator::start_loop(uint32_t period_ms, Callback<void(float)> on_update,
                              uint64_t now_ms) {
    if (reduced_motion_ || period_ms == 0 || !on_update) {
        if (on_update) {
            on_update(0.5f);
        }
        return 0;
    }
    uint64_t base_ms = (now_ms > 0) ? now_ms : monotonic_ms();
    Track tr;
    tr.id = next_id_++;
    tr.from = 0.0f;
    tr.to = 1.0f;
    tr.start_ms = base_ms;
    tr.duration_ms = period_ms;
    tr.ease_kind = Ease::Linear;
    tr.looping = true;
    tr.canceled = false;
    tr.on_update = ui::move(on_update);
    uint64_t id = tr.id;
    if (!tracks_.push_back(ui::move(tr))) {
        return 0;
    }
    ensure_timer();
    return id;
}

uint64_t Animator::start_transition(TransitionKind kind,
                                    Callback<void(const TransitionSample &)> on_update,
                                    Callback<void()> on_complete, uint64_t now_ms) {
    return start(
        0.0f, 1.0f, default_transition_ms(kind), default_transition_ease(kind),
        [kind, cb = ui::move(on_update)](float p) {
            if (cb) {
                cb(sample_transition(kind, p));
            }
        },
        ui::move(on_complete), 0, now_ms);
}

bool Animator::cancel(uint64_t id) {
    if (id == 0) {
        return false;
    }
    for (size_t i = 0; i < tracks_.size(); i++) {
        if (tracks_[i].id == id && !tracks_[i].canceled) {
            tracks_[i].canceled = true;
            tracks_[i].on_update.reset();
            tracks_[i].on_complete.reset();
            if (!ticking_) {
                tracks_.erase(i);
                stop_timer_if_idle();
            }
            return true;
        }
    }
    return false;
}

void Animator::cancel_all() {
    for (size_t i = 0; i < tracks_.size(); i++) {
        tracks_[i].canceled = true;
        tracks_[i].on_update.reset();
        tracks_[i].on_complete.reset();
    }
    if (!ticking_) {
        tracks_.clear();
    }
    if (loop_ && timer_id_ != 0) {
        loop_->cancel_timer(timer_id_);
        timer_id_ = 0;
    }
}

size_t Animator::active_count() const {
    size_t n = 0;
    for (size_t i = 0; i < tracks_.size(); i++) {
        if (!tracks_[i].canceled) {
            n++;
        }
    }
    return n;
}

void Animator::sweep_canceled() {
    size_t i = 0;
    while (i < tracks_.size()) {
        if (tracks_[i].canceled) {
            tracks_.erase(i);
        } else {
            i++;
        }
    }
}

void Animator::tick(uint64_t now_ms) {
    uint64_t now = (now_ms > 0) ? now_ms : monotonic_ms();
    ticking_ = true;

    /* Snapshot ids so callbacks may safely start or cancel animations. */
    Vec<uint64_t> ids;
    ids.reserve(tracks_.size());
    for (size_t i = 0; i < tracks_.size(); i++) {
        if (!tracks_[i].canceled) {
            ids.push_back(tracks_[i].id);
        }
    }

    for (size_t k = 0; k < ids.size(); k++) {
        uint64_t id = ids[k];
        for (size_t i = 0; i < tracks_.size(); i++) {
            Track &tr = tracks_[i];
            if (tr.id != id || tr.canceled) {
                continue;
            }
            if (now < tr.start_ms) {
                break;
            }
            uint64_t elapsed = now - tr.start_ms;
            if (tr.looping) {
                float phase =
                    static_cast<float>(elapsed % tr.duration_ms) / static_cast<float>(tr.duration_ms);
                Callback<void(float)> upd = tr.on_update;
                if (upd) {
                    upd(phase);
                }
            } else if (elapsed >= tr.duration_ms) {
                float final_val = tr.to;
                Callback<void(float)> upd = tr.on_update;
                Callback<void()> done = tr.on_complete;
                tr.canceled = true;
                tr.on_update.reset();
                tr.on_complete.reset();
                if (upd) {
                    upd(final_val);
                }
                if (done) {
                    done();
                }
            } else {
                float raw_t = static_cast<float>(elapsed) / static_cast<float>(tr.duration_ms);
                float e = ease(tr.ease_kind, raw_t);
                float val = lerp_f(tr.from, tr.to, e);
                Callback<void(float)> upd = tr.on_update;
                if (upd) {
                    upd(val);
                }
            }
            break;
        }
    }

    ticking_ = false;
    sweep_canceled();
    stop_timer_if_idle();
}

} // namespace ui
