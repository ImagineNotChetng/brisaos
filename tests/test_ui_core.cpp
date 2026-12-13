#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "app.hpp"
#include "base.hpp"
#include "compositor.hpp"
#include "loop.hpp"
#include "output.hpp"
#include "widget.hpp"

#include <assert.h>
#include <linux/input-event-codes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

uint32_t pixel_at(const comp::HeadlessOutput &out, int32_t x, int32_t y) {
    return out.front_pixels()[static_cast<size_t>(y) * static_cast<size_t>(out.width()) +
                              static_cast<size_t>(x)];
}

void test_vec_and_string() {
    ui::Vec<int> vi;
    assert(vi.empty());
    for (int i = 0; i < 32; i++) {
        assert(vi.push_back(i * 3));
    }
    assert(vi.size() == 32);
    assert(vi[0] == 0 && vi[31] == 93);
    assert(vi.insert(2, 999));
    assert(vi.size() == 33 && vi[2] == 999 && vi[3] == 6);
    vi.erase(2);
    assert(vi.size() == 32 && vi[2] == 6);
    vi.pop_back();
    assert(vi.size() == 31);

    ui::Vec<ui::String> vs;
    assert(vs.push_back(ui::String("hello")));
    assert(vs.push_back(ui::String("world")));
    assert(vs.insert(1, ui::String("brisa")));
    assert(vs.size() == 3);
    assert(vs[0] == "hello" && vs[1] == "brisa" && vs[2] == "world");

    ui::Vec<ui::String> vs_copy(vs);
    assert(vs_copy.size() == 3 && vs_copy[1] == "brisa");
    ui::Vec<ui::String> vs_moved(ui::move(vs_copy));
    assert(vs_copy.empty() && vs_moved.size() == 3 && vs_moved[2] == "world");

    ui::String s("abc");
    assert(s.size() == 3 && s == "abc");
    assert(s.append("def"));
    assert(s == "abcdef");
    assert(s.append(s.c_str(), s.size())); /* self-append */
    assert(s == "abcdefabcdef");
    assert(s.insert(6, "-"));
    assert(s == "abcdef-abcdef");
    s.erase(6, 1);
    assert(s == "abcdefabcdef");
    assert(s.substr(3, 4) == "defa");
    assert(s.find("def") == 3);
    assert(s.starts_with("abc") && s.ends_with("def"));
    assert(!s.starts_with("xyz"));
    ui::String fmt = ui::String::format("v=%d %s", 42, "ok");
    assert(fmt == "v=42 ok");
    s.clear();
    assert(s.empty() && strcmp(s.c_str(), "") == 0);
}

int g_fn_cb_hits = 0;
int plain_fn_cb(int x) {
    g_fn_cb_hits += x;
    return g_fn_cb_hits;
}

void test_callback() {
    ui::Callback<int(int)> empty;
    assert(!empty);

    g_fn_cb_hits = 0;
    ui::Callback<int(int)> f1(&plain_fn_cb);
    assert(f1);
    assert(f1(5) == 5);
    assert(f1(7) == 12);

    /* Inline small-buffer capture (<= 32 bytes). */
    int acc = 10;
    ui::Callback<int(int)> f2([&acc](int v) {
        acc += v;
        return acc;
    });
    assert(f2(3) == 13);
    ui::Callback<int(int)> f2_copy(f2);
    assert(f2_copy(4) == 17);

    /* Heap-backed large capture (> 32 bytes). */
    struct BigCap {
        uint64_t vals[8];
    };
    BigCap big = {{1, 2, 3, 4, 5, 6, 7, 8}};
    ui::Callback<int(int)> f3([big](int mult) {
        int sum = 0;
        for (int i = 0; i < 8; i++) {
            sum += static_cast<int>(big.vals[i]);
        }
        return sum * mult;
    });
    assert(f3(2) == 72);
    ui::Callback<int(int)> f3_copy(f3);
    ui::Callback<int(int)> f3_moved(ui::move(f3));
    assert(!f3 && f3_copy(1) == 36 && f3_moved(3) == 108);
    f3_moved.reset();
    assert(!f3_moved);
}

void test_damage_tracker() {
    ui::DamageTracker dt;
    assert(dt.empty());
    dt.add(gfx::Rect{10, 10, 20, 20});
    dt.add(gfx::Rect{12, 12, 5, 5}); /* Contained inside first rect. */
    assert(dt.count() == 1);
    dt.add(gfx::Rect{40, 30, 10, 15});
    assert(dt.count() == 2);
    gfx::Rect bb = dt.bounding_rect(gfx::Rect{0, 0, 100, 100});
    assert(bb.x == 10 && bb.y == 10 && bb.w == 40 && bb.h == 35);

    /* Overflow (> MAX_RECTS) collapses safely and never drops pixels. */
    for (int i = 0; i < 40; i++) {
        dt.add(gfx::Rect{i * 2, i * 2, 4, 4});
    }
    assert(dt.count() > 0 && dt.count() <= ui::DamageTracker::MAX_RECTS);
    gfx::Rect ob = dt.bounding_rect(gfx::Rect{0, 0, 200, 200});
    assert(ob.x == 0 && ob.y == 0 && ob.w >= 82 && ob.h >= 82);

    dt.add_all();
    assert(dt.full());
    gfx::Rect full_bb = dt.bounding_rect(gfx::Rect{0, 0, 80, 60});
    assert(full_bb.x == 0 && full_bb.y == 0 && full_bb.w == 80 && full_bb.h == 60);
    dt.clear();
    assert(dt.empty());
}

void test_event_loop_timers_and_fds() {
    ui::EventLoop loop;
    int oneshot_hits = 0;
    int repeat_hits = 0;
    int idle_hits = 0;
    int pipe_bytes = 0;

    int pipefd[2] = {-1, -1};
    assert(pipe(pipefd) == 0);

    uint64_t fd_id = loop.add_fd(pipefd[0], POLLIN, [&](short revents) {
        if (revents & POLLIN) {
            char buf[16];
            ssize_t n = read(pipefd[0], buf, sizeof(buf));
            if (n > 0) {
                pipe_bytes += static_cast<int>(n);
            }
            loop.remove_fd(fd_id);
        }
    });
    assert(fd_id > 0 && loop.active_fd_count() == 1);

    assert(loop.post_idle([&]() { idle_hits++; }));

    uint64_t t_one = loop.add_timer(15, 0, [&]() { oneshot_hits++; });
    assert(t_one > 0);

    uint64_t t_rep = 0;
    t_rep = loop.add_timer(10, 15, [&]() {
        repeat_hits++;
        if (repeat_hits >= 3) {
            assert(loop.cancel_timer(t_rep));
            loop.quit(7);
        }
    });
    assert(t_rep > 0 && loop.active_timer_count() == 2);

    const char msg[] = "ping";
    assert(write(pipefd[1], msg, 4) == 4);

    int rc = loop.run();
    assert(rc == 7);
    assert(oneshot_hits == 1);
    assert(repeat_hits == 3);
    assert(idle_hits == 1);
    assert(pipe_bytes == 4);
    assert(loop.active_timer_count() == 0);
    assert(loop.active_fd_count() == 0);

    /* Idle step with no work sleeps cleanly for the requested timeout. */
    uint64_t t0 = ui::monotonic_ms();
    int ev = loop.step(25);
    uint64_t dt = ui::monotonic_ms() - t0;
    assert(ev == 0);
    assert(dt >= 15);

    close(pipefd[0]);
    close(pipefd[1]);
}

void send_key(comp::Compositor &c, uint16_t code, int32_t value) {
    struct gfx_input_event ev{};
    ev.type = GFX_INPUT_KEY;
    ev.code = code;
    ev.value = value;
    c.feed_input_event(ev);
}

void send_ptr_abs(comp::Compositor &c, int32_t x, int32_t y) {
    struct gfx_input_event ev{};
    ev.type = GFX_INPUT_POINTER_ABS;
    ev.x = x;
    ev.y = y;
    c.feed_input_event(ev);
}

void send_ptr_btn(comp::Compositor &c, uint16_t btn, int32_t value) {
    struct gfx_input_event ev{};
    ev.type = GFX_INPUT_POINTER_BUTTON;
    ev.code = btn;
    ev.value = value;
    c.feed_input_event(ev);
}

void test_wayland_client_window_and_input() {
    char tmp_dir[] = "/tmp/brisa-ui-core-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "UI-TEST-1"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-ui-test";
    cfg.keymap_name = nullptr;
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.repeat_rate = 50;
    cfg.repeat_delay = 40;
    cfg.open_evdev = false;
    cfg.verbose = false;
    cfg.install_signals = false;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);

    int sync_pipe[2] = {-1, -1};
    assert(pipe(sync_pipe) == 0);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(sync_pipe[0]);
        ui::App app;
        if (!app.connect("wayland-ui-test")) {
            _exit(10);
        }
        if (!app.connected() || app.output_count() != 1 || !app.has_xkb_keymap()) {
            _exit(11);
        }

        ui::WindowOptions wopts;
        wopts.title = "UI Core Test";
        wopts.app_id = "org.brisa.uicore";
        wopts.width = 240;
        wopts.height = 160;
        wopts.client_side_decorations = false;
        wopts.transparent = false;

        ui::Window *win = app.create_window(wopts);
        if (!win) {
            _exit(12);
        }

        bool paint_green_patch = false;
        int got_click_count = 0;
        bool got_lower_a = false;
        bool got_upper_a = false;
        bool got_repeat_a = false;
        bool got_scale_200 = false;
        bool got_popup_dismissed = false;
        bool vetoed_first_close = false;
        bool got_close = false;
        ui::Popup *popup = nullptr;

        win->on_paint = [&](gfx::Canvas &canvas, gfx::Rect, uint32_t scale_120) {
            canvas.fill_rect(canvas.bounds(), gfx::Color::rgb(30, 80, 180));
            if (paint_green_patch) {
                int32_t s = ui::scale_to_phys(40, scale_120);
                canvas.fill_rect(gfx::Rect{0, 0, s, s}, gfx::Color::rgb(40, 200, 70));
            }
        };

        win->on_resize = [&](const ui::ResizeEvent &ev) {
            if (ev.scale_120 == 240u) {
                got_scale_200 = true;
                char tag = 'S';
                ssize_t ign = write(sync_pipe[1], &tag, 1);
                (void)ign;
            }
        };

        win->on_pointer = [&](const ui::PointerEvent &ev) {
            if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
                got_click_count = ev.click_count;
                if (ev.click_count == 1) {
                    /* Trigger partial damage repaint + open an anchored popup. */
                    paint_green_patch = true;
                    win->invalidate_rect(gfx::Rect{0, 0, 40, 40});
                } else if (ev.click_count == 2 && !popup) {
                    ui::PopupOptions popts;
                    popts.parent_window = win;
                    popts.anchor_rect = gfx::Rect{10, 10, 20, 20};
                    popts.width = 60;
                    popts.height = 40;
                    popts.grab = true;
                    popts.transparent = false;
                    popup = app.create_popup(popts);
                    if (popup) {
                        popup->on_paint = [](gfx::Canvas &canvas, gfx::Rect, uint32_t) {
                            canvas.fill_rect(canvas.bounds(), gfx::Color::rgb(220, 60, 40));
                        };
                        popup->on_dismiss = [&]() { got_popup_dismissed = true; };
                    }
                    char tag = 'P';
                    ssize_t ign = write(sync_pipe[1], &tag, 1);
                    (void)ign;
                }
            }
        };

        win->on_key = [&](const ui::KeyEvent &ev) {
            if (ev.kind == ui::KeyEventKind::Down) {
                if (!ev.repeat && strcmp(ev.utf8, "a") == 0) {
                    got_lower_a = true;
                } else if (ev.repeat && strcmp(ev.utf8, "a") == 0) {
                    got_repeat_a = true;
                    char tag = 'R';
                    ssize_t ign = write(sync_pipe[1], &tag, 1);
                    (void)ign;
                } else if (!ev.repeat && strcmp(ev.utf8, "A") == 0 && (ev.modifiers & ui::MOD_SHIFT)) {
                    got_upper_a = true;
                    char tag = 'K';
                    ssize_t ign = write(sync_pipe[1], &tag, 1);
                    (void)ign;
                }
            }
        };

        win->on_close_request = [&]() -> bool {
            if (!vetoed_first_close) {
                vetoed_first_close = true;
                win->invalidate();
                char tag = 'V';
                ssize_t ign = write(sync_pipe[1], &tag, 1);
                (void)ign;
                return false;
            }
            return true;
        };

        win->on_close = [&]() {
            got_close = true;
            app.quit(0);
        };

        /* Run until initial configure and first frame commit. */
        uint64_t deadline = ui::monotonic_ms() + 3000;
        while ((!win->configured() || win->frames_committed() < 1) && ui::monotonic_ms() < deadline) {
            app.step(10);
        }
        if (!win->configured() || !win->server_side_decorations() || win->frames_committed() < 1) {
            _exit(13);
        }

        char ready = '1';
        if (write(sync_pipe[1], &ready, 1) != 1) {
            _exit(14);
        }

        /* Safety timeout so test cannot hang. */
        app.loop().add_timer(5000, 0, [&]() { app.quit(99); });
        int rc = app.run();
        if (rc != 0) {
            _exit(20 + rc);
        }
        if (popup) {
            app.destroy_popup(popup);
        }
        if (got_click_count < 2 || !got_lower_a || !got_repeat_a || !got_upper_a ||
            !got_scale_200 || !got_popup_dismissed || !vetoed_first_close || !got_close) {
            fprintf(stderr,
                    "ui_core check failed: clicks=%d a=%d rep=%d A=%d s200=%d pop=%d veto=%d close=%d\n",
                    got_click_count, got_lower_a, got_repeat_a, got_upper_a, got_scale_200,
                    got_popup_dismissed, vetoed_first_close, got_close);
            _exit(15);
        }
        app.destroy_window(win);
        app.disconnect();
        close(sync_pipe[1]);
        _exit(0);
    }

    close(sync_pipe[1]);

    auto wait_sync_byte = [&](char expected, uint64_t timeout_ms) {
        uint64_t end = ui::monotonic_ms() + timeout_ms;
        while (ui::monotonic_ms() < end) {
            compositor.step(5);
            struct pollfd p = {sync_pipe[0], POLLIN, 0};
            if (poll(&p, 1, 0) > 0 && (p.revents & POLLIN)) {
                char c = 0;
                if (read(sync_pipe[0], &c, 1) == 1 && c == expected) {
                    return true;
                }
            }
            int wst = 0;
            if (waitpid(child, &wst, WNOHANG) == child) {
                fprintf(stderr, "child exited early while waiting for '%c': exited=%d code=%d sig=%d\n",
                        expected, WIFEXITED(wst), WIFEXITED(wst) ? WEXITSTATUS(wst) : -1,
                        WIFSIGNALED(wst) ? WTERMSIG(wst) : 0);
                return false;
            }
        }
        return false;
    };

    /* 1. Wait for client to map and paint initial blue window. */
    assert(wait_sync_byte('1', 3000));
    for (int i = 0; i < 10 && compositor.mapped_surface_count() == 0; i++) {
        compositor.step(5);
    }
    assert(compositor.mapped_surface_count() == 1);
    uint32_t win_id = compositor.mapped_surface_id_at(0);
    gfx::Rect geom = compositor.surface_geometry_by_id(win_id);
    assert(geom.w == 240 && geom.h == 160);
    assert(compositor.surface_has_ssd(win_id));
    assert(pixel_at(headless, geom.x + 120, geom.y + 80) == gfx::Color::rgb(30, 80, 180).to_argb());

    /* 2. Single-click inside window -> client repaints 40x40 green damaged patch. */
    send_ptr_abs(compositor, geom.x + 100, geom.y + 80);
    send_ptr_btn(compositor, BTN_LEFT, 1);
    send_ptr_btn(compositor, BTN_LEFT, 0);
    for (int i = 0; i < 20; i++) {
        compositor.step(10);
        if (pixel_at(headless, geom.x + 10, geom.y + 10) == gfx::Color::rgb(40, 200, 70).to_argb()) {
            break;
        }
    }
    assert(pixel_at(headless, geom.x + 10, geom.y + 10) == gfx::Color::rgb(40, 200, 70).to_argb());
    assert(pixel_at(headless, geom.x + 120, geom.y + 80) == gfx::Color::rgb(30, 80, 180).to_argb());

    /* 3. Second click within 400ms (double-click) -> client opens grabbed popup. */
    send_ptr_btn(compositor, BTN_LEFT, 1);
    send_ptr_btn(compositor, BTN_LEFT, 0);
    assert(wait_sync_byte('P', 2000));
    for (int i = 0; i < 15 && compositor.mapped_surface_count() < 2; i++) {
        compositor.step(10);
    }
    assert(compositor.mapped_surface_count() == 2);

    /* Dismiss grabbed popup by pressing Esc. */
    send_key(compositor, KEY_ESC, 1);
    send_key(compositor, KEY_ESC, 0);
    for (int i = 0; i < 15; i++) {
        compositor.step(5);
    }

    /* 4. Hold 'a' until client key-repeat fires, then release and press Shift+A. */
    send_key(compositor, KEY_A, 1);
    assert(wait_sync_byte('R', 2000));
    send_key(compositor, KEY_A, 0);
    compositor.step(5);

    send_key(compositor, KEY_LEFTSHIFT, 1);
    send_key(compositor, KEY_A, 1);
    send_key(compositor, KEY_A, 0);
    send_key(compositor, KEY_LEFTSHIFT, 0);
    assert(wait_sync_byte('K', 2000));

    /* 5. Switch output scale to 200% (HiDPI) and verify client receives preferred_scale(240). */
    assert(compositor.set_output_scale(1, comp::SCALE_200));
    assert(wait_sync_byte('S', 2000));

    /* 6. First close request is vetoed via on_close_request; second close exits cleanly. */
    assert(compositor.close_surface_by_id(win_id));
    assert(wait_sync_byte('V', 2000));
    assert(compositor.close_surface_by_id(win_id));

    int status = 0;
    uint64_t wait_end = ui::monotonic_ms() + 3000;
    while (waitpid(child, &status, WNOHANG) == 0 && ui::monotonic_ms() < wait_end) {
        compositor.step(10);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
        fprintf(stderr, "child failed: exited=%d status=%d\n", WIFEXITED(status),
                WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        assert(false);
    }

    close(sync_pipe[0]);
    compositor.destroy();
    rmdir(tmp_dir);
}

void test_wayland_client_csd_fallback() {
    char tmp_dir[] = "/tmp/brisa-ui-csd-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    assert(chmod(tmp_dir, 0700) == 0);
    assert(setenv("XDG_RUNTIME_DIR", tmp_dir, 1) == 0);

    comp::HeadlessOutput headless;
    assert(headless.init(640, 480, 60, "UI-CSD-1"));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-ui-csd";
    cfg.keymap_name = nullptr;
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.repeat_rate = 50;
    cfg.repeat_delay = 40;
    cfg.open_evdev = false;
    cfg.verbose = false;
    cfg.install_signals = false;
    cfg.disable_ssd = true;

    comp::Compositor compositor;
    assert(compositor.init(headless.output(), cfg));
    assert(compositor.step(0) == 0);

    int sync_pipe[2] = {-1, -1};
    assert(pipe(sync_pipe) == 0);

    pid_t child = fork();
    assert(child >= 0);
    if (child == 0) {
        close(sync_pipe[0]);
        ui::App app;
        if (!app.connect("wayland-ui-csd")) {
            _exit(10);
        }

        ui::WindowOptions wopts;
        wopts.title = "CSD";
        wopts.app_id = "org.brisa.uicsd";
        wopts.width = 240;
        wopts.height = 160;
        wopts.client_side_decorations = false;
        wopts.transparent = false;

        ui::Window *win = app.create_window(wopts);
        if (!win) {
            _exit(11);
        }

        bool got_client_click = false;
        bool got_close = false;

        win->on_paint = [&](gfx::Canvas &canvas, gfx::Rect, uint32_t) {
            canvas.fill_rect(canvas.bounds(), gfx::Color::rgb(40, 120, 200));
        };

        win->on_pointer = [&](const ui::PointerEvent &ev) {
            if (ev.kind == ui::PointerEventKind::Down && ev.button == ui::MouseButton::Left) {
                if (ev.x == 60 && ev.y == 25) {
                    got_client_click = true;
                    char tag = 'C';
                    ssize_t ign = write(sync_pipe[1], &tag, 1);
                    (void)ign;
                }
            }
        };

        win->on_close = [&]() {
            got_close = true;
            app.quit(0);
        };

        uint64_t deadline = ui::monotonic_ms() + 3000;
        while ((!win->configured() || win->frames_committed() < 1) && ui::monotonic_ms() < deadline) {
            app.step(10);
        }
        if (!win->configured() || win->server_side_decorations() || !win->has_auto_csd() ||
            win->csd_top_inset() != 32 || win->width() != 240 || win->height() != 160 ||
            win->frames_committed() < 1) {
            _exit(12);
        }

        char ready = '1';
        if (write(sync_pipe[1], &ready, 1) != 1) {
            _exit(13);
        }

        app.loop().add_timer(5000, 0, [&]() { app.quit(99); });
        int rc = app.run();
        if (rc != 0 || !got_client_click || !got_close) {
            _exit(14);
        }
        app.destroy_window(win);
        app.disconnect();
        close(sync_pipe[1]);
        _exit(0);
    }

    close(sync_pipe[1]);

    auto wait_sync_byte = [&](char expected, uint64_t timeout_ms) {
        uint64_t end = ui::monotonic_ms() + timeout_ms;
        while (ui::monotonic_ms() < end) {
            compositor.step(5);
            struct pollfd p = {sync_pipe[0], POLLIN, 0};
            if (poll(&p, 1, 0) > 0 && (p.revents & POLLIN)) {
                char c = 0;
                if (read(sync_pipe[0], &c, 1) == 1 && c == expected) {
                    return true;
                }
            }
            int wst = 0;
            if (waitpid(child, &wst, WNOHANG) == child) {
                return false;
            }
        }
        return false;
    };

    assert(wait_sync_byte('1', 3000));
    for (int i = 0; i < 10 && compositor.mapped_surface_count() == 0; i++) {
        compositor.step(5);
    }
    assert(compositor.mapped_surface_count() == 1);
    uint32_t win_id = compositor.mapped_surface_id_at(0);
    gfx::Rect geom = compositor.surface_geometry_by_id(win_id);
    assert(geom.w == 240 && geom.h == 192);
    assert(!compositor.surface_has_ssd(win_id));

    /* Titlebar backdrop at (100, 16) and client blue fill at (120, 32 + 80). */
    assert(pixel_at(headless, geom.x + 100, geom.y + 16) == gfx::Color::rgb(32, 38, 52).to_argb());
    assert(pixel_at(headless, geom.x + 120, geom.y + 112) == gfx::Color::rgb(40, 120, 200).to_argb());

    /* Click in client area: surface y = 32 + 25 must arrive as client y = 25. */
    send_ptr_abs(compositor, geom.x + 60, geom.y + 57);
    send_ptr_btn(compositor, BTN_LEFT, 1);
    send_ptr_btn(compositor, BTN_LEFT, 0);
    assert(wait_sync_byte('C', 2000));

    /* Click the CSD close button on the top-right of the titlebar. */
    send_ptr_abs(compositor, geom.x + 225, geom.y + 16);
    send_ptr_btn(compositor, BTN_LEFT, 1);
    send_ptr_btn(compositor, BTN_LEFT, 0);

    int status = 0;
    uint64_t wait_end = ui::monotonic_ms() + 3000;
    while (waitpid(child, &status, WNOHANG) == 0 && ui::monotonic_ms() < wait_end) {
        compositor.step(10);
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        kill(child, SIGKILL);
        waitpid(child, &status, 0);
        fprintf(stderr, "csd child failed: exited=%d status=%d\n", WIFEXITED(status),
                WIFEXITED(status) ? WEXITSTATUS(status) : -1);
        assert(false);
    }

    close(sync_pipe[0]);
    compositor.destroy();
    rmdir(tmp_dir);
}

void test_paint_context_empty_push_clip() {
    uint32_t fb[160 * 60];
    for (size_t i = 0; i < 160u * 60u; i++) {
        fb[i] = gfx::Color::rgb(10, 20, 30).to_argb();
    }
    gfx::Canvas canvas(fb, 160, 60);
    ui::PaintContext ctx(canvas, 120u, gfx::Rect{100, 10, 50, 40});
    gfx::Rect initial_logical = ctx.clip_logical();
    gfx::Rect initial_phys = canvas.clip();
    assert(initial_phys.x == 100 && initial_phys.y == 10 && initial_phys.w == 50 &&
           initial_phys.h == 40);

    /* Disjoint sub-clip returns false without corrupting the active clip or depth stack. */
    assert(!ctx.push_clip(gfx::Rect{0, 10, 80, 40}));
    assert(ctx.clip_logical().x == initial_logical.x);
    assert(ctx.clip_logical().y == initial_logical.y);
    assert(ctx.clip_logical().w == initial_logical.w);
    assert(ctx.clip_logical().h == initial_logical.h);
    assert(canvas.clip().x == initial_phys.x && canvas.clip().y == initial_phys.y &&
           canvas.clip().w == initial_phys.w && canvas.clip().h == initial_phys.h);

    /* Intersecting push/pop and subsequent draw still target the active partial clip. */
    assert(ctx.push_clip(gfx::Rect{110, 15, 30, 20}));
    ctx.fill_rect(gfx::Rect{100, 10, 50, 40}, gfx::Color::rgb(200, 80, 40));
    ctx.pop_clip();

    assert(fb[15 * 160 + 110] == gfx::Color::rgb(200, 80, 40).to_argb());
    assert(fb[10 * 160 + 100] == gfx::Color::rgb(10, 20, 30).to_argb());
}

} // namespace

int main() {
    test_vec_and_string();
    test_callback();
    test_damage_tracker();
    test_paint_context_empty_push_clip();
    test_event_loop_timers_and_fds();
    test_wayland_client_window_and_input();
    test_wayland_client_csd_fallback();
    printf("[PASS] test_ui_core\n");
    return 0;
}
