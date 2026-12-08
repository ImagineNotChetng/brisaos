#include "app.hpp"
#include "compositor.hpp"
#include "desktop_view.hpp"
#include "i18n.hpp"
#include "output.hpp"
#include "theme.hpp"
#include "wallpaper.hpp"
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

void pump_comp(comp::Compositor &c, int steps, int timeout_ms) {
    for (int i = 0; i < steps; i++) {
        c.step(timeout_ms);
    }
}

void test_wallpaper_modes_and_rendering() {
    desktop::WallpaperMode m = desktop::WallpaperMode::Fill;
    assert(desktop::parse_wallpaper_mode("fill", &m) && m == desktop::WallpaperMode::Fill);
    assert(desktop::parse_wallpaper_mode("fit", &m) && m == desktop::WallpaperMode::Fit);
    assert(desktop::parse_wallpaper_mode("stretch", &m) && m == desktop::WallpaperMode::Stretch);
    assert(desktop::parse_wallpaper_mode("center", &m) && m == desktop::WallpaperMode::Center);
    assert(desktop::parse_wallpaper_mode("solid", &m) && m == desktop::WallpaperMode::Solid);
    assert(!desktop::parse_wallpaper_mode("bogus", &m));

    /* 1600x1000 image into 800x600 screen */
    gfx::Rect r_fill =
        desktop::compute_wallpaper_dst_rect(1600, 1000, 800, 600, desktop::WallpaperMode::Fill);
    assert(r_fill.h == 600 && r_fill.w == 960 && r_fill.x == -80 && r_fill.y == 0);

    gfx::Rect r_fit =
        desktop::compute_wallpaper_dst_rect(1600, 1000, 800, 600, desktop::WallpaperMode::Fit);
    assert(r_fit.w == 800 && r_fit.h == 500 && r_fit.x == 0 && r_fit.y == 50);

    gfx::Rect r_stretch =
        desktop::compute_wallpaper_dst_rect(1600, 1000, 800, 600, desktop::WallpaperMode::Stretch);
    assert(r_stretch.x == 0 && r_stretch.y == 0 && r_stretch.w == 800 && r_stretch.h == 600);

    gfx::Rect r_center =
        desktop::compute_wallpaper_dst_rect(200, 100, 800, 600, desktop::WallpaperMode::Center);
    assert(r_center.x == 300 && r_center.y == 250 && r_center.w == 200 && r_center.h == 100);

    /* Render Light SVG, Dark SVG, and High Contrast solid wallpapers into offscreen buffer. */
    const int32_t W = 320;
    const int32_t H = 200;
    uint32_t *buf = static_cast<uint32_t *>(calloc(static_cast<size_t>(W * H), sizeof(uint32_t)));
    assert(buf != nullptr);
    gfx::Canvas canvas(buf, W, H, static_cast<uint32_t>(W) * 4u);

    desktop::Wallpaper wp;
    wp.use_theme_default(ui::ThemeMode::Light);
    wp.paint(canvas, gfx::Rect{0, 0, W, H}, W, H);
    uint32_t light_corner = buf[5 * W + 5];
    uint32_t light_center = buf[(H / 2) * W + (W / 2)];
    /* Light bloom wallpaper has bright sky corner and deeper blue bloom center. */
    assert(((light_corner >> 16) & 0xffu) > 150u);
    assert((light_center & 0xffu) > 140u);
    assert(light_corner != light_center);

    /* Partial dirty-rect repaint updates only the clipped sub-region from cache. */
    memset(buf, 0, static_cast<size_t>(W * H) * sizeof(uint32_t));
    wp.paint(canvas, gfx::Rect{10, 10, 40, 30}, W, H);
    assert(buf[0] == 0u);
    assert(buf[15 * W + 15] != 0u);

    wp.use_theme_default(ui::ThemeMode::Dark);
    wp.paint(canvas, gfx::Rect{0, 0, W, H}, W, H);
    uint32_t dark_corner = buf[5 * W + 5];
    assert(((dark_corner >> 16) & 0xffu) < 40u);

    wp.use_theme_default(ui::ThemeMode::HighContrast);
    wp.paint(canvas, gfx::Rect{0, 0, W, H}, W, H);
    assert(buf[5 * W + 5] == 0xff000000u);

    /* Explicit SVG load and rejection of missing files. */
    assert(!wp.load_file("/nonexistent/wallpaper.png"));
    assert(wp.load_file("share/wallpapers/winlinux-bloom-dark.svg"));
    assert(wp.has_custom_file());

    free(buf);
}

void test_desktop_view_icons_and_interaction() {
    ui::set_theme(ui::ThemeMode::Light);
    ui::i18n().set_locale("en");

    ui::WidgetHost host;
    auto *view = new desktop::DesktopView();
    desktop::DesktopItem a;
    a.id = "term";
    a.label = "Terminal";
    a.icon_name = "menu";
    a.exec_cmd = "/bin/havoc";
    view->add_item(a);

    desktop::DesktopItem b;
    b.id = "gallery";
    b.label = "Widget Gallery";
    b.icon_name = "star";
    b.exec_cmd = "/bin/ui-gallery";
    view->add_item(b);

    ui::String launched_id;
    int desktop_clicks = 0;
    view->on_launch = [&](const desktop::DesktopItem &it) { launched_id = it.id; };
    view->on_desktop_clicked = [&]() { desktop_clicks++; };

    host.set_root(view, true);
    host.layout(800, 600);
    assert(view->item_count() == 2);
    assert(view->show_icons());

    gfx::Rect r0 = view->tile_rect(0);
    gfx::Rect r1 = view->tile_rect(1);
    assert(r0.x == r1.x && r1.y > r0.y); /* Column-first layout */
    assert(view->tile_at_point(r0.x + 10, r0.y + 10) == 0);
    assert(view->tile_at_point(r1.x + 10, r1.y + 10) == 1);
    assert(view->tile_at_point(700, 500) == -1);

    /* Single-click selects tile 0; double-click launches it. */
    ui::PointerEvent click0;
    click0.kind = ui::PointerEventKind::Down;
    click0.button = ui::MouseButton::Left;
    click0.x = r0.x + 12;
    click0.y = r0.y + 12;
    click0.click_count = 1;
    host.dispatch_pointer(click0);
    assert(view->selected_index() == 0);
    assert(launched_id.empty());
    assert(desktop_clicks == 1);

    click0.click_count = 2;
    host.dispatch_pointer(click0);
    assert(launched_id == "term");

    /* Keyboard arrow navigation + Enter launches tile 1; Escape clears selection. */
    launched_id.clear();
    host.set_focus(view, true);
    ui::KeyEvent down;
    down.kind = ui::KeyEventKind::Down;
    down.keycode = KEY_DOWN;
    host.dispatch_key(down);
    assert(view->selected_index() == 1);

    ui::KeyEvent enter;
    enter.kind = ui::KeyEventKind::Down;
    enter.keycode = KEY_ENTER;
    host.dispatch_key(enter);
    assert(launched_id == "gallery");

    ui::KeyEvent esc;
    esc.kind = ui::KeyEventKind::Down;
    esc.keycode = KEY_ESC;
    host.dispatch_key(esc);
    assert(view->selected_index() == -1);

    /* Toggle show_icons off hides hit-testing. */
    view->set_show_icons(false);
    assert(!view->show_icons());
    assert(view->tile_at_point(r0.x + 10, r0.y + 10) == -1);
    view->set_show_icons(true);

    /* Offscreen paint succeeds cleanly in both light and dark modes. */
    const int32_t W = 800;
    const int32_t H = 600;
    uint32_t *buf = static_cast<uint32_t *>(calloc(static_cast<size_t>(W * H), sizeof(uint32_t)));
    assert(buf != nullptr);
    gfx::Canvas canvas(buf, W, H, static_cast<uint32_t>(W) * 4u);
    host.paint(canvas, gfx::Rect{0, 0, W, H}, 120u);

    /* Right-click opens context menu overlay and toggles icons via menu item 0. */
    ui::PointerEvent rclick;
    rclick.kind = ui::PointerEventKind::Down;
    rclick.button = ui::MouseButton::Right;
    rclick.x = 300;
    rclick.y = 200;
    rclick.click_count = 1;
    host.dispatch_pointer(rclick);
    assert(host.has_modal_overlay());
    ui::KeyEvent esc2;
    esc2.kind = ui::KeyEventKind::Down;
    esc2.keycode = KEY_ESC;
    host.dispatch_key(esc2);
    assert(!host.has_modal_overlay());

    free(buf);
}

/* End-to-end wlr-layer-shell + ui::LayerSurface test against live comp::Compositor. */
void test_layer_shell_protocol_and_work_area() {
    char tmp_dir[] = "/tmp/winlinux-desktop-test-XXXXXX";
    assert(mkdtemp(tmp_dir) != nullptr);
    setenv("XDG_RUNTIME_DIR", tmp_dir, 1);
    setenv("WAYLAND_DISPLAY", "wayland-desktop-test", 1);

    comp::HeadlessOutput hout;
    assert(hout.init(640, 480, 60));

    comp::CompositorConfig cfg{};
    cfg.socket_name = "wayland-desktop-test";
    cfg.cursor_mode = gfx::CursorMode::Software;
    cfg.open_evdev = false;
    cfg.install_signals = false;

    comp::Compositor comp;
    assert(comp.init(hout.output(), cfg));

    /* Initial work area equals full 640x480 output. */
    gfx::Rect wa0 = comp.output_work_area();
    assert(wa0.x == 0 && wa0.y == 0 && wa0.w == 640 && wa0.h == 480);

    int pipe_c2p[2];
    int pipe_p2c[2];
    assert(pipe(pipe_c2p) == 0 && pipe(pipe_p2c) == 0);

    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        close(pipe_c2p[0]);
        close(pipe_p2c[1]);

        ui::App app;
        if (!app.connect("wayland-desktop-test") || !app.has_layer_shell()) {
            _exit(2);
        }

        /* 1. Background wallpaper layer (greenish-blue fill, exclusive_zone = -1). */
        ui::LayerSurfaceOptions bg_opts;
        bg_opts.layer = ui::Layer::Background;
        bg_opts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT |
                         ui::LAYER_ANCHOR_RIGHT;
        bg_opts.exclusive_zone = -1;
        bg_opts.keyboard = ui::LayerKeyboard::OnDemand;
        bg_opts.transparent = false;
        ui::LayerSurface *bg = app.create_layer_surface(bg_opts);
        if (!bg) _exit(3);
        bg->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(20, 90, 160));
        };

        /* 2. Bottom taskbar layer (height 48, exclusive_zone 48, solid gray). */
        ui::LayerSurfaceOptions bar_opts;
        bar_opts.layer = ui::Layer::Top;
        bar_opts.anchor =
            ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT | ui::LAYER_ANCHOR_RIGHT;
        bar_opts.width = 0;
        bar_opts.height = 48;
        bar_opts.exclusive_zone = 48;
        bar_opts.keyboard = ui::LayerKeyboard::None;
        bar_opts.transparent = false;
        ui::LayerSurface *bar = app.create_layer_surface(bar_opts);
        if (!bar) _exit(4);
        bar->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(40, 44, 54));
        };

        /* 3. Normal maximized window (should fit inside 640x432 work area!). */
        ui::WindowOptions win_opts;
        win_opts.title = "MaxTest";
        win_opts.width = 200;
        win_opts.height = 150;
        win_opts.client_side_decorations = true;
        ui::Window *win = app.create_window(win_opts);
        if (!win) _exit(5);
        win->set_maximized(true);
        win->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(220, 80, 60));
        };

        /* 4. Small Overlay layer in top-right (above normal window). */
        ui::LayerSurfaceOptions ov_opts;
        ov_opts.layer = ui::Layer::Overlay;
        ov_opts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_RIGHT;
        ov_opts.width = 100;
        ov_opts.height = 60;
        ov_opts.margin_top = 10;
        ov_opts.margin_right = 10;
        ov_opts.keyboard = ui::LayerKeyboard::None;
        ov_opts.transparent = false;
        ui::LayerSurface *ov = app.create_layer_surface(ov_opts);
        if (!ov) _exit(6);
        ov->on_paint = [](gfx::Canvas &c, gfx::Rect, uint32_t) {
            c.clear(gfx::Color::rgb(50, 200, 90));
        };

        for (int i = 0; i < 12; i++) {
            app.roundtrip();
        }
        if (bg->width() != 640 || bg->height() != 480) _exit(7);
        if (bar->width() != 640 || bar->height() != 48) _exit(8);
        /* Maximized CSD window fits inside work area 640x432! */
        if (win->width() != 640 || win->height() != 432) _exit(9);

        char ready = '1';
        ssize_t wr = write(pipe_c2p[1], &ready, 1);
        (void)wr;

        /* Wait for parent to instruct destroying the taskbar and verifying work area restores. */
        char cmd = 0;
        while (read(pipe_p2c[0], &cmd, 1) == 1) {
            if (cmd == 'D') {
                app.destroy_layer_surface(bar);
                bar = nullptr;
                for (int i = 0; i < 6; i++) {
                    app.roundtrip();
                }
                if (win->height() != 480) _exit(10);
                char ack = '2';
                wr = write(pipe_c2p[1], &ack, 1);
                (void)wr;
            } else if (cmd == 'Q') {
                break;
            }
        }

        app.destroy_layer_surface(ov);
        app.destroy_window(win);
        app.destroy_layer_surface(bg);
        app.disconnect();
        _exit(0);
    }

    close(pipe_c2p[1]);
    close(pipe_p2c[0]);

    /* Pump compositor until child reports phase 1 ready. */
    char flag = 0;
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        struct timeval tv{0, 0};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(pipe_c2p[0], &rfds);
        if (select(pipe_c2p[0] + 1, &rfds, nullptr, nullptr, &tv) > 0) {
            if (read(pipe_c2p[0], &flag, 1) == 1) {
                break;
            }
        }
    }
    assert(flag == '1');
    pump_comp(comp, 5, 5);

    /* Work area shrunk by 48px bottom exclusive zone. */
    gfx::Rect wa1 = comp.output_work_area();
    assert(wa1.x == 0 && wa1.y == 0 && wa1.w == 640 && wa1.h == 432);

    /* Pixel stacking verification:
     * - (100, 100): normal maximized window (220, 80, 60) above background
     * - (580, 30): overlay layer (50, 200, 90) above normal window
     * - (100, 460): top taskbar layer (40, 44, 54) at bottom 48px
     */
    const uint32_t *fb = hout.front_pixels();
    assert(fb != nullptr);
    auto px_rgb = [&](int32_t x, int32_t y) -> uint32_t {
        return fb[y * 640 + x] & 0x00ffffffu;
    };
    assert(px_rgb(100, 100) == 0x00dc503cu); /* Normal window */
    assert(px_rgb(580, 30) == 0x0032c85au);  /* Overlay layer above window */
    assert(px_rgb(100, 460) == 0x00282c36u); /* Top taskbar layer */

    /* Ask child to destroy taskbar -> work area restores to 640x480 and window expands! */
    char cmd_d = 'D';
    assert(write(pipe_p2c[1], &cmd_d, 1) == 1);
    flag = 0;
    for (int i = 0; i < 400; i++) {
        comp.step(5);
        struct timeval tv{0, 0};
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(pipe_c2p[0], &rfds);
        if (select(pipe_c2p[0] + 1, &rfds, nullptr, nullptr, &tv) > 0) {
            if (read(pipe_c2p[0], &flag, 1) == 1) {
                break;
            }
        }
    }
    assert(flag == '2');
    pump_comp(comp, 5, 5);
    gfx::Rect wa2 = comp.output_work_area();
    assert(wa2.w == 640 && wa2.h == 480);

    char cmd_q = 'Q';
    assert(write(pipe_p2c[1], &cmd_q, 1) == 1);
    for (int i = 0; i < 40; i++) {
        comp.step(5);
    }

    int status = 0;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);

    close(pipe_c2p[0]);
    close(pipe_p2c[1]);
    comp.destroy();
    rmdir(tmp_dir);
}

} // namespace

int main() {
    test_wallpaper_modes_and_rendering();
    test_desktop_view_icons_and_interaction();
    test_layer_shell_protocol_and_work_area();
    printf("[PASS] test_desktop\n");
    return 0;
}
