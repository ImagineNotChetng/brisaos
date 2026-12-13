#ifndef BRISA_DESKTOP_LIVE_SYNC_HPP
#define BRISA_DESKTOP_LIVE_SYNC_HPP

#include "base.hpp"
#include "canvas.hpp"
#include "theme.hpp"
#include "wallpaper.hpp"

#include <stdint.h>

namespace desktop {

enum LiveConfigFlag : uint32_t {
    LIVE_CHANGE_NONE = 0,
    LIVE_CHANGE_THEME = 1u << 0,
    LIVE_CHANGE_WALLPAPER = 1u << 1,
    LIVE_CHANGE_PINS = 1u << 2,
    LIVE_CHANGE_DISPLAY = 1u << 3,
    LIVE_CHANGE_SETTINGS = 1u << 4,
    LIVE_CHANGE_AUTH = 1u << 5,
    LIVE_CHANGE_APPS = 1u << 6,
    LIVE_CHANGE_TIME = 1u << 7,
};

struct WallpaperConfState {
    bool has_mode = false;
    WallpaperMode mode = WallpaperMode::Fill;
    bool has_path = false;
    ui::String path;
    bool has_color = false;
    gfx::Color color = gfx::Color::rgb(0, 0, 0);
    bool has_accent = false;
    gfx::Color accent = ui::DEFAULT_ACCENT_LIGHT;
};

struct DesktopIconOverride {
    ui::String id;
    bool enabled = false;
};

struct BrisaSettingsConfState {
    bool has_lang = false;
    ui::String lang;
    bool has_theme = false;
    ui::ThemeMode theme = ui::ThemeMode::Light;
    bool has_accent = false;
    gfx::Color accent = ui::DEFAULT_ACCENT_LIGHT;
    bool has_wallpaper_path = false;
    ui::String wallpaper_path;
    bool has_wallpaper_mode = false;
    WallpaperMode wallpaper_mode = WallpaperMode::Fill;
    bool has_wallpaper_color = false;
    gfx::Color wallpaper_color = gfx::Color::rgb(0, 0, 0);
    bool has_brightness = false;
    int32_t brightness = 80;
    bool has_dnd = false;
    bool dnd = false;
    bool has_reduced_motion = false;
    bool reduced_motion = false;
    bool has_focus_ring = false;
    bool focus_ring = false;
    bool has_text_scale = false;
    float text_scale = 1.0f;
    bool has_use_24h = false;
    bool use_24h = true;
    ui::Vec<DesktopIconOverride> desktop_icon_overrides;
};

/* Parses #RRGGBB or RRGGBB hex color into an opaque gfx::Color. */
bool parse_hex_color(const char *s, gfx::Color *out_color);

/* Parses runtime $XDG_RUNTIME_DIR/theme.conf ("light"|"dark"|"hc"). */
bool parse_theme_conf(const char *path, ui::ThemeMode *out_mode);

/* Parses runtime $XDG_RUNTIME_DIR/wallpaper.conf (mode, path, color, accent). */
bool parse_wallpaper_conf(const char *path, WallpaperConfState *out);

/* Parses runtime $XDG_RUNTIME_DIR/brisa-settings.conf INI subset used by desktop-shell. */
bool parse_brisa_settings_conf(const char *path, BrisaSettingsConfState *out);

/* Non-blocking inotify directory watcher integrated into ui::EventLoop (~0% idle CPU). */
class LiveConfigWatcher {
  public:
    LiveConfigWatcher();
    ~LiveConfigWatcher();

    LiveConfigWatcher(const LiveConfigWatcher &) = delete;
    LiveConfigWatcher &operator=(const LiveConfigWatcher &) = delete;

    /* Starts watching runtime_dir, optional auth file directory, and optional user apps dir. */
    bool open(const char *runtime_dir, const char *auth_file_path = nullptr,
              const char *user_apps_dir = nullptr);
    void close();

    int fd() const { return fd_; }
    bool is_open() const { return fd_ >= 0; }

    /* Drains pending inotify events and returns bitmask of LiveConfigFlag changes. */
    uint32_t drain_changed_mask();

  private:
    int fd_;
    int rt_wd_;
    int auth_wd_;
    int apps_wd_;
    int etc_wd_;
    ui::String auth_basename_;
};

} // namespace desktop

#endif
