#include "app.hpp"
#include "desktop_view.hpp"
#include "i18n.hpp"
#include "theme.hpp"
#include "widget.hpp"

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/signalfd.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

void usage() {
    printf("Usage: desktop-shell [--theme light|dark|hc] [--lang en|es] "
           "[--wallpaper PATH] [--wallpaper-mode fill|fit|stretch|center|solid] "
           "[--no-icons] [--wait-ms MS] [-v]\n");
    printf("  --theme MODE            Initial theme: light (default), dark, or hc\n");
    printf("  --lang CODE             Initial language: en or es\n");
    printf("  --wallpaper PATH        Custom PNG, JPEG, or SVG wallpaper path\n");
    printf("  --wallpaper-mode MODE   Scaling mode: fill (default), fit, stretch, center, solid\n");
    printf("  --no-icons              Hide desktop icons\n");
    printf("  --wait-ms MS            Wait up to MS for compositor socket (default: 4000)\n");
    printf("  -v                      Verbose lifecycle logging\n");
}

/* Reaps exited background child processes without blocking. */
void reap_children() {
    while (waitpid(-1, nullptr, WNOHANG) > 0) {
    }
}

/* Spawns a desktop application command asynchronously in its own session. */
bool launch_command(const char *cmd, bool verbose) {
    if (!cmd || !cmd[0]) {
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        printf("[ERR] desktop-shell: fork failed for '%s': %s\n", cmd, strerror(errno));
        return false;
    }
    if (pid == 0) {
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, nullptr);
        setsid();
        execl("/bin/sh", "sh", "-c", cmd, static_cast<char *>(nullptr));
        _exit(127);
    }
    if (verbose) {
        printf("[OK] desktop-shell: launched '%s' (pid=%d)\n", cmd, static_cast<int>(pid));
        fflush(stdout);
    }
    return true;
}

const char *theme_name(ui::ThemeMode m) {
    switch (m) {
    case ui::ThemeMode::Dark:
        return "dark";
    case ui::ThemeMode::HighContrast:
        return "hc";
    case ui::ThemeMode::Light:
    default:
        return "light";
    }
}

void populate_default_desktop_icons(desktop::DesktopView &view) {
    view.clear_items();
    desktop::DesktopItem term;
    term.id = "terminal";
    term.label = ui::tr("desktop.terminal");
    term.icon_name = "menu";
    term.exec_cmd = "/bin/havoc /bin/sh";
    view.add_item(term);

    desktop::DesktopItem gallery;
    gallery.id = "ui-gallery";
    gallery.label = ui::tr("desktop.gallery");
    gallery.icon_name = "star";
    gallery.exec_cmd = "/bin/ui-gallery";
    view.add_item(gallery);
}

} // namespace

int main(int argc, char **argv) {
    ui::ThemeMode init_theme = ui::ThemeMode::Light;
    const char *init_lang = nullptr;
    const char *wallpaper_path = nullptr;
    desktop::WallpaperMode wp_mode = desktop::WallpaperMode::Fill;
    bool show_icons = true;
    int32_t wait_ms = 4000;
    bool verbose = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        } else if (strcmp(argv[i], "--theme") == 0 && i + 1 < argc) {
            const char *t = argv[++i];
            if (strcmp(t, "light") == 0) {
                init_theme = ui::ThemeMode::Light;
            } else if (strcmp(t, "dark") == 0) {
                init_theme = ui::ThemeMode::Dark;
            } else if (strcmp(t, "hc") == 0) {
                init_theme = ui::ThemeMode::HighContrast;
            } else {
                printf("[ERR] desktop-shell: invalid theme '%s'\n", t);
                return 1;
            }
        } else if (strcmp(argv[i], "--lang") == 0 && i + 1 < argc) {
            init_lang = argv[++i];
        } else if (strcmp(argv[i], "--wallpaper") == 0 && i + 1 < argc) {
            wallpaper_path = argv[++i];
        } else if (strcmp(argv[i], "--wallpaper-mode") == 0 && i + 1 < argc) {
            if (!desktop::parse_wallpaper_mode(argv[++i], &wp_mode)) {
                printf("[ERR] desktop-shell: invalid wallpaper mode '%s'\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "--no-icons") == 0) {
            show_icons = false;
        } else if (strcmp(argv[i], "--wait-ms") == 0 && i + 1 < argc) {
            wait_ms = atoi(argv[++i]);
            if (wait_ms < 0) wait_ms = 0;
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = true;
        } else {
            usage();
            return 1;
        }
    }

    ui::set_theme(init_theme);
    if (init_lang) {
        ui::i18n().set_locale(init_lang);
    }

    /* Block SIGINT/SIGTERM/SIGCHLD so EventLoop handles shutdown and reaping via signalfd. */
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGCHLD);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    int sig_fd = signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);

    ui::App app;
    bool connected = false;
    int32_t waited = 0;
    while (!connected) {
        if (app.connect()) {
            connected = true;
            break;
        }
        if (waited >= wait_ms) {
            break;
        }
        usleep(50000);
        waited += 50;
    }
    if (!connected) {
        printf("[ERR] desktop-shell: failed to connect to Wayland compositor\n");
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }
    if (!app.has_layer_shell()) {
        printf("[ERR] desktop-shell: compositor does not expose zwlr_layer_shell_v1\n");
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    if (sig_fd >= 0) {
        app.loop().add_fd(sig_fd, POLLIN, [&app, sig_fd](short) {
            struct signalfd_siginfo info;
            while (read(sig_fd, &info, sizeof(info)) == static_cast<ssize_t>(sizeof(info))) {
                if (info.ssi_signo == SIGCHLD) {
                    reap_children();
                } else if (info.ssi_signo == SIGINT || info.ssi_signo == SIGTERM) {
                    app.quit(0);
                }
            }
        });
    }

    ui::LayerSurfaceOptions bg_opts;
    bg_opts.layer = ui::Layer::Background;
    bg_opts.anchor = ui::LAYER_ANCHOR_TOP | ui::LAYER_ANCHOR_BOTTOM | ui::LAYER_ANCHOR_LEFT |
                     ui::LAYER_ANCHOR_RIGHT;
    bg_opts.width = 0;
    bg_opts.height = 0;
    bg_opts.exclusive_zone = -1;
    bg_opts.keyboard = ui::LayerKeyboard::OnDemand;
    bg_opts.ns = "winlinux-desktop";
    bg_opts.transparent = false;

    ui::LayerSurface *bg_surface = app.create_layer_surface(bg_opts);
    if (!bg_surface) {
        printf("[ERR] desktop-shell: failed to create desktop layer surface\n");
        if (sig_fd >= 0) close(sig_fd);
        return 1;
    }

    ui::WidgetHost bg_host;
    bg_host.attach_layer_surface(bg_surface);

    auto *desktop_view = new desktop::DesktopView();
    desktop_view->set_show_icons(show_icons);
    desktop_view->wallpaper().set_mode(wp_mode);
    if (wallpaper_path) {
        if (!desktop_view->wallpaper().load_file(wallpaper_path)) {
            printf("[ERR] desktop-shell: failed to load wallpaper '%s', using default\n",
                   wallpaper_path);
        }
    } else {
        desktop_view->wallpaper().use_theme_default(init_theme);
    }
    populate_default_desktop_icons(*desktop_view);

    desktop_view->on_launch = [verbose](const desktop::DesktopItem &item) {
        launch_command(item.exec_cmd.c_str(), verbose);
    };
    desktop_view->on_request_theme = [&bg_host, desktop_view](ui::ThemeMode mode) {
        ui::set_theme(mode);
        desktop_view->on_theme_changed(mode);
        bg_host.invalidate_all();
    };

    bg_host.set_root(desktop_view, true);

    bool printed_ready = false;
    bg_surface->on_frame = [&]() {
        if (!printed_ready && bg_surface->configured()) {
            printed_ready = true;
            printf("[READY] desktop-shell theme=%s lang=%s size=%dx%d scale=%u%% icons=%s\n",
                   theme_name(ui::active_theme_mode()), ui::i18n().current_locale(),
                   bg_surface->width(), bg_surface->height(),
                   (bg_surface->scale_120() * 100u + 60u) / 120u,
                   desktop_view->show_icons() ? "on" : "off");
            fflush(stdout);
        }
    };
    bg_surface->on_closed = [&app]() { app.quit(0); };

    if (verbose) {
        printf("[OK] desktop-shell: started (pid=%d)\n", static_cast<int>(getpid()));
        fflush(stdout);
    }

    int rc = app.run();

    bg_host.attach_layer_surface(nullptr);
    app.destroy_layer_surface(bg_surface);
    app.disconnect();
    if (sig_fd >= 0) {
        close(sig_fd);
    }
    reap_children();

    if (verbose) {
        printf("[OK] desktop-shell: exiting (rc=%d)\n", rc);
        fflush(stdout);
    }
    return rc;
}
