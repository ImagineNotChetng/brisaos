#include "animation.hpp"
#include "widgets.hpp"

#include <assert.h>
#include <math.h>
#include <stdio.h>

namespace {

bool approx(float a, float b, float eps = 0.01f) {
    return fabsf(a - b) <= eps;
}

void test_easing_curves_and_lerp() {
    ui::Ease all[] = {
        ui::Ease::Linear,           ui::Ease::EaseInCubic,  ui::Ease::EaseOutCubic,
        ui::Ease::EaseInOutCubic,   ui::Ease::EaseOutQuint, ui::Ease::FluentDecelerate,
        ui::Ease::FluentAccelerate, ui::Ease::FluentStandard,
    };
    for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        assert(approx(ui::ease(all[i], -0.5f), 0.0f));
        assert(approx(ui::ease(all[i], 0.0f), 0.0f));
        assert(approx(ui::ease(all[i], 1.0f), 1.0f));
        assert(approx(ui::ease(all[i], 1.5f), 1.0f));
        float prev = 0.0f;
        for (int s = 1; s <= 20; s++) {
            float v = ui::ease(all[i], static_cast<float>(s) / 20.0f);
            assert(v >= prev - 1e-4f);
            prev = v;
        }
    }

    /* FluentDecelerate starts faster than Linear; FluentAccelerate starts slower. */
    assert(ui::ease(ui::Ease::FluentDecelerate, 0.25f) > 0.45f);
    assert(ui::ease(ui::Ease::FluentAccelerate, 0.25f) < 0.15f);

    gfx::Color mid_c = ui::lerp_color(gfx::Color::rgba(0, 100, 200, 0),
                                      gfx::Color::rgba(200, 200, 100, 200), 0.5f);
    assert(mid_c.r == 100 && mid_c.g == 150 && mid_c.b == 150 && mid_c.a == 100);

    gfx::Rect mid_r = ui::lerp_rect(gfx::Rect{0, 10, 100, 50}, gfx::Rect{20, 30, 200, 150}, 0.5f);
    assert(mid_r.x == 10 && mid_r.y == 20 && mid_r.w == 150 && mid_r.h == 100);
}

void test_transitions_and_deterministic_animator() {
    ui::TransitionSample open0 = ui::sample_transition(ui::TransitionKind::Open, 0.0f);
    ui::TransitionSample open1 = ui::sample_transition(ui::TransitionKind::Open, 1.0f);
    assert(approx(open0.opacity, 0.0f) && open0.scale < 1.0f && open0.offset_y > 0);
    assert(approx(open1.opacity, 1.0f) && approx(open1.scale, 1.0f) && open1.offset_y == 0);

    ui::TransitionSample min1 = ui::sample_transition(ui::TransitionKind::Minimize, 1.0f);
    assert(approx(min1.opacity, 0.0f) && min1.scale < 0.9f && min1.offset_y >= 40);

    ui::Animator anim;
    float latest = -1.0f;
    int done_hits = 0;

    uint64_t id = anim.start(
        0.0f, 100.0f, 200, ui::Ease::Linear, [&](float v) { latest = v; },
        [&]() { done_hits++; }, 50, 1000);
    assert(id > 0 && anim.active_count() == 1);

    /* Before delay elapses (1000 + 50), animation hasn't updated yet. */
    anim.tick(1040);
    assert(latest < 0.0f && done_hits == 0);

    /* Halfway through duration (1050 + 100 = 1150) -> 50.0f. */
    anim.tick(1150);
    assert(approx(latest, 50.0f) && done_hits == 0 && anim.active_count() == 1);

    /* At end (1050 + 200 = 1250) -> 100.0f and completes cleanly. */
    anim.tick(1250);
    assert(approx(latest, 100.0f) && done_hits == 1 && anim.active_count() == 0);

    /* Transition helper drives Open transition on Animator. */
    ui::TransitionSample last_tr{};
    int tr_done = 0;
    anim.start_transition(
        ui::TransitionKind::Close, [&](const ui::TransitionSample &s) { last_tr = s; },
        [&]() { tr_done++; }, 2000);
    anim.tick(2060);
    assert(last_tr.opacity > 0.0f && last_tr.opacity < 1.0f && tr_done == 0);
    anim.tick(2150);
    assert(approx(last_tr.opacity, 0.0f) && tr_done == 1 && anim.active_count() == 0);

    /* Looping animation runs until canceled. */
    ui::ProgressBar prog(0.0f, true);
    uint64_t loop_id =
        anim.start_loop(1000, [&](float p) { prog.set_pulse_phase(p); }, 3000);
    assert(loop_id > 0);
    anim.tick(3250);
    assert(approx(prog.pulse_phase(), 0.25f));
    anim.tick(4750);
    assert(approx(prog.pulse_phase(), 0.75f));
    assert(anim.cancel(loop_id) && anim.active_count() == 0);

    /* Reduced motion completes immediately without queuing a track. */
    anim.set_reduced_motion(true);
    ui::ToggleSwitch sw("Motion", false);
    int rm_done = 0;
    uint64_t rm_id = anim.start(
        0.0f, 1.0f, 200, ui::Ease::FluentStandard, [&](float t) { sw.set_thumb_progress(t); },
        [&]() { rm_done++; }, 0, 5000);
    assert(rm_id == 0 && approx(sw.thumb_progress(), 1.0f) && rm_done == 1 &&
           anim.active_count() == 0);
}

void test_event_loop_idle_disarm() {
    ui::EventLoop loop;
    ui::Animator anim(&loop);
    assert(loop.active_timer_count() == 0);

    int updates = 0;
    bool finished = false;
    anim.start(
        0.0f, 1.0f, 60, ui::Ease::EaseOutCubic, [&](float) { updates++; },
        [&]() {
            finished = true;
            loop.quit(0);
        });
    /* Exactly 1 timer armed while animating. */
    assert(loop.active_timer_count() == 1);

    int rc = loop.run();
    assert(rc == 0 && finished && updates >= 2);
    /* Timer automatically disarmed when idle -> 0% idle CPU. */
    assert(anim.active_count() == 0);
    assert(loop.active_timer_count() == 0);
}

} // namespace

int main() {
    test_easing_curves_and_lerp();
    test_transitions_and_deterministic_animator();
    test_event_loop_idle_disarm();
    printf("[PASS] test_ui_animation\n");
    return 0;
}
