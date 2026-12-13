#include "live_sync.hpp"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <unistd.h>

namespace desktop {

namespace {

void trim_ascii(char *s) {
    if (!s) return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' ||
                       s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t') start++;
    if (start > 0) memmove(s, s + start, len - start + 1);
}

bool parse_theme_str(const char *s, ui::ThemeMode *out_mode) {
    if (!s || !out_mode) return false;
    if (strcmp(s, "light") == 0) {
        *out_mode = ui::ThemeMode::Light;
        return true;
    }
    if (strcmp(s, "dark") == 0) {
        *out_mode = ui::ThemeMode::Dark;
        return true;
    }
    if (strcmp(s, "hc") == 0 || strcmp(s, "high_contrast") == 0 ||
        strcmp(s, "high-contrast") == 0) {
        *out_mode = ui::ThemeMode::HighContrast;
        return true;
    }
    return false;
}

bool parse_bool_str(const char *s, bool *out) {
    if (!s || !out) return false;
    if (strcmp(s, "1") == 0 || strcmp(s, "true") == 0 || strcmp(s, "yes") == 0 ||
        strcmp(s, "on") == 0) {
        *out = true;
        return true;
    }
    if (strcmp(s, "0") == 0 || strcmp(s, "false") == 0 || strcmp(s, "no") == 0 ||
        strcmp(s, "off") == 0) {
        *out = false;
        return true;
    }
    return false;
}

int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

const char *path_basename_ptr(const char *p) {
    if (!p) return "";
    const char *slash = strrchr(p, '/');
    return slash ? (slash + 1) : p;
}

ui::String path_dirname(const char *p) {
    if (!p || !p[0]) return ui::String("");
    const char *slash = strrchr(p, '/');
    if (!slash) return ui::String(".");
    if (slash == p) return ui::String("/");
    return ui::String(p, static_cast<size_t>(slash - p));
}

} // namespace

bool parse_hex_color(const char *s, gfx::Color *out_color) {
    if (!s || !out_color) return false;
    if (s[0] == '#') s++;
    if (strlen(s) != 6) return false;
    int v[6];
    for (int i = 0; i < 6; i++) {
        v[i] = hex_val(s[i]);
        if (v[i] < 0) return false;
    }
    uint8_t r = static_cast<uint8_t>((v[0] << 4) | v[1]);
    uint8_t g = static_cast<uint8_t>((v[2] << 4) | v[3]);
    uint8_t b = static_cast<uint8_t>((v[4] << 4) | v[5]);
    *out_color = gfx::Color::rgb(r, g, b);
    return true;
}

bool parse_theme_conf(const char *path, ui::ThemeMode *out_mode) {
    if (!path || !out_mode) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char buf[64] = {};
    bool ok = false;
    if (fgets(buf, sizeof(buf), f)) {
        trim_ascii(buf);
        ok = parse_theme_str(buf, out_mode);
    }
    fclose(f);
    return ok;
}

bool parse_wallpaper_conf(const char *path, WallpaperConfState *out) {
    if (!path || !out) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    *out = WallpaperConfState();
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        trim_ascii(line);
        if (line[0] == '\0' || line[0] == '#') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line;
        char *v = eq + 1;
        trim_ascii(k);
        trim_ascii(v);
        if (strcmp(k, "mode") == 0) {
            WallpaperMode m = WallpaperMode::Fill;
            if (parse_wallpaper_mode(v, &m)) {
                out->has_mode = true;
                out->mode = m;
            }
        } else if (strcmp(k, "path") == 0) {
            out->has_path = true;
            out->path = v;
        } else if (strcmp(k, "color") == 0) {
            gfx::Color c;
            if (parse_hex_color(v, &c)) {
                out->has_color = true;
                out->color = c;
            }
        } else if (strcmp(k, "accent") == 0) {
            gfx::Color c;
            if (parse_hex_color(v, &c)) {
                out->has_accent = true;
                out->accent = c;
            }
        }
    }
    fclose(f);
    return true;
}

bool parse_brisa_settings_conf(const char *path, BrisaSettingsConfState *out) {
    if (!path || !out) return false;
    FILE *f = fopen(path, "r");
    if (!f) return false;
    *out = BrisaSettingsConfState();
    char line[512];
    char section[64] = {};
    while (fgets(line, sizeof(line), f)) {
        trim_ascii(line);
        if (line[0] == '\0' || line[0] == '#' || line[0] == ';') continue;
        size_t len = strlen(line);
        if (line[0] == '[' && len > 2 && line[len - 1] == ']') {
            line[len - 1] = '\0';
            snprintf(section, sizeof(section), "%.63s", line + 1);
            trim_ascii(section);
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = line;
        char *v = eq + 1;
        trim_ascii(k);
        trim_ascii(v);

        char full_key[256];
        if (section[0] && strchr(k, '.') == nullptr) {
            snprintf(full_key, sizeof(full_key), "%.63s.%.180s", section, k);
        } else {
            snprintf(full_key, sizeof(full_key), "%.255s", k);
        }

        if (strcmp(full_key, "locale.lang") == 0) {
            if (strcmp(v, "en") == 0 || strcmp(v, "es") == 0) {
                out->has_lang = true;
                out->lang = v;
            }
        } else if (strcmp(full_key, "appearance.theme") == 0) {
            ui::ThemeMode m = ui::ThemeMode::Light;
            if (parse_theme_str(v, &m)) {
                out->has_theme = true;
                out->theme = m;
            }
        } else if (strcmp(full_key, "appearance.accent") == 0) {
            gfx::Color c;
            if (parse_hex_color(v, &c)) {
                out->has_accent = true;
                out->accent = c;
            }
        } else if (strcmp(full_key, "appearance.wallpaper_path") == 0) {
            out->has_wallpaper_path = true;
            out->wallpaper_path = v;
        } else if (strcmp(full_key, "appearance.wallpaper_mode") == 0) {
            WallpaperMode m = WallpaperMode::Fill;
            if (parse_wallpaper_mode(v, &m)) {
                out->has_wallpaper_mode = true;
                out->wallpaper_mode = m;
            }
        } else if (strcmp(full_key, "appearance.wallpaper_color") == 0) {
            gfx::Color c;
            if (parse_hex_color(v, &c)) {
                out->has_wallpaper_color = true;
                out->wallpaper_color = c;
            }
        } else if (strcmp(full_key, "display.brightness") == 0) {
            char *end = nullptr;
            long b = strtol(v, &end, 10);
            if (end && *end == '\0' && b >= 5 && b <= 100) {
                out->has_brightness = true;
                out->brightness = static_cast<int32_t>(b);
            }
        } else if (strcmp(full_key, "time.use_24h") == 0) {
            bool b = true;
            if (parse_bool_str(v, &b)) {
                out->has_use_24h = true;
                out->use_24h = b;
            }
        } else if (strncmp(full_key, "desktop.icon.", 13) == 0 && full_key[13]) {
            const char *aid = full_key + 13;
            bool ok_id = isalnum(static_cast<unsigned char>(aid[0])) != 0;
            for (size_t i = 0; ok_id && aid[i]; i++) {
                unsigned char c = static_cast<unsigned char>(aid[i]);
                if (i >= 64 || !(isalnum(c) || c == '.' || c == '_' || c == '-') ||
                    (c == '.' && aid[i + 1] == '.')) {
                    ok_id = false;
                }
            }
            bool b = false;
            if (ok_id && parse_bool_str(v, &b)) {
                DesktopIconOverride ov;
                ov.id = aid;
                ov.enabled = b;
                out->desktop_icon_overrides.push_back(ui::move(ov));
            }
        } else if (strcmp(full_key, "notifications.dnd") == 0) {
            bool b = false;
            if (parse_bool_str(v, &b)) {
                out->has_dnd = true;
                out->dnd = b;
            }
        } else if (strcmp(full_key, "a11y.reduced_motion") == 0) {
            bool b = false;
            if (parse_bool_str(v, &b)) {
                out->has_reduced_motion = true;
                out->reduced_motion = b;
            }
        } else if (strcmp(full_key, "a11y.always_focus_ring") == 0) {
            bool b = false;
            if (parse_bool_str(v, &b)) {
                out->has_focus_ring = true;
                out->focus_ring = b;
            }
        } else if (strcmp(full_key, "a11y.text_scale") == 0) {
            char *end = nullptr;
            float ts = strtof(v, &end);
            if (end && *end == '\0' && ts >= 0.75f && ts <= 2.50f) {
                out->has_text_scale = true;
                out->text_scale = ts;
            }
        }
    }
    fclose(f);
    return true;
}

LiveConfigWatcher::LiveConfigWatcher()
    : fd_(-1), rt_wd_(-1), auth_wd_(-1), apps_wd_(-1), etc_wd_(-1) {}

LiveConfigWatcher::~LiveConfigWatcher() {
    close();
}

bool LiveConfigWatcher::open(const char *runtime_dir, const char *auth_file_path,
                             const char *user_apps_dir) {
    close();
    fd_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd_ < 0) {
        return false;
    }
    constexpr uint32_t MASK = IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE;
    if (runtime_dir && runtime_dir[0]) {
        rt_wd_ = inotify_add_watch(fd_, runtime_dir, MASK);
    }

    const char *ap = (auth_file_path && auth_file_path[0]) ? auth_file_path : "/etc/brisa-auth.conf";
    ui::String adir = path_dirname(ap);
    auth_basename_ = path_basename_ptr(ap);
    if (!adir.empty()) {
        if (runtime_dir && strcmp(adir.c_str(), runtime_dir) == 0 && rt_wd_ >= 0) {
            auth_wd_ = rt_wd_;
        } else {
            auth_wd_ = inotify_add_watch(fd_, adir.c_str(), MASK);
        }
    }

    if (user_apps_dir && user_apps_dir[0]) {
        apps_wd_ = inotify_add_watch(fd_, user_apps_dir, MASK);
    }

    etc_wd_ = inotify_add_watch(fd_, "/etc", MASK | IN_DELETE);

    if (rt_wd_ < 0 && auth_wd_ < 0 && apps_wd_ < 0) {
        close();
        return false;
    }
    return true;
}

void LiveConfigWatcher::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    rt_wd_ = -1;
    auth_wd_ = -1;
    apps_wd_ = -1;
    etc_wd_ = -1;
    auth_basename_.clear();
}

uint32_t LiveConfigWatcher::drain_changed_mask() {
    if (fd_ < 0) return LIVE_CHANGE_NONE;
    uint32_t changed = LIVE_CHANGE_NONE;
    alignas(struct inotify_event) char buf[2048];
    while (true) {
        ssize_t n = read(fd_, buf, sizeof(buf));
        if (n <= 0) {
            break;
        }
        ssize_t off = 0;
        while (off < n) {
            const auto *ev = reinterpret_cast<const struct inotify_event *>(buf + off);
            if (ev->len > 0 && ev->name[0]) {
                if (ev->wd == rt_wd_) {
                    if (strcmp(ev->name, "theme.conf") == 0) {
                        changed |= LIVE_CHANGE_THEME;
                    } else if (strcmp(ev->name, "wallpaper.conf") == 0) {
                        changed |= LIVE_CHANGE_WALLPAPER;
                    } else if (strcmp(ev->name, "desktop-pins.conf") == 0) {
                        changed |= LIVE_CHANGE_PINS;
                    } else if (strcmp(ev->name, "display.conf") == 0) {
                        changed |= LIVE_CHANGE_DISPLAY;
                    } else if (strcmp(ev->name, "brisa-settings.conf") == 0) {
                        changed |= LIVE_CHANGE_SETTINGS;
                    }
                }
                if (auth_wd_ >= 0 && ev->wd == auth_wd_ &&
                    strcmp(ev->name, auth_basename_.c_str()) == 0) {
                    changed |= LIVE_CHANGE_AUTH;
                }
                if (apps_wd_ >= 0 && ev->wd == apps_wd_) {
                    size_t nlen = strlen(ev->name);
                    if (nlen > 4 && strcmp(ev->name + nlen - 4, ".app") == 0) {
                        changed |= LIVE_CHANGE_APPS;
                    }
                }
                if (etc_wd_ >= 0 && ev->wd == etc_wd_ && strcmp(ev->name, "localtime") == 0) {
                    changed |= LIVE_CHANGE_TIME;
                }
            }
            off += static_cast<ssize_t>(sizeof(struct inotify_event) + ev->len);
        }
    }
    return changed;
}

} // namespace desktop
