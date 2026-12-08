#ifndef WINLINUX_DESKTOP_SYS_CONTROLS_HPP
#define WINLINUX_DESKTOP_SYS_CONTROLS_HPP

#include "base.hpp"
#include "theme.hpp"

#include <stdint.h>

namespace desktop {

struct NetworkStatus {
    bool daemon_reachable = false;
    bool online = false;
    ui::String primary_iface;
    ui::String ip_cidr;
};

struct BatteryStatus {
    bool present = false;
    int32_t percent = -1; /* 0..100 when present, -1 when AC/absent */
    bool charging = false;
    ui::String status_text;
};

/* System state & control bridge for Quick Settings: network (netd), battery, backlight, volume. */
class SystemControls {
  public:
    SystemControls();

    /* Overrides default OS paths for deterministic host unit testing. */
    void set_net_socket_path(const char *path) { net_sock_path_ = path ? path : ""; }
    void set_power_supply_dir(const char *dir) { power_dir_ = dir ? dir : ""; }
    void set_backlight_dir(const char *dir) { backlight_dir_ = dir ? dir : ""; }
    void set_state_dir(const char *dir) { state_dir_ = dir ? dir : ""; }

    void refresh_all();
    bool refresh_network();
    bool toggle_network();
    bool refresh_battery();
    bool refresh_brightness();
    bool set_brightness(int32_t percent);

    void load_audio_state();
    bool set_volume(int32_t percent);
    bool set_volume_muted(bool muted);
    bool save_theme_mode(ui::ThemeMode mode) const;

    const NetworkStatus &network() const { return net_; }
    const BatteryStatus &battery() const { return bat_; }
    int32_t brightness_percent() const { return brightness_; }
    bool has_hardware_backlight() const { return has_hw_backlight_; }
    int32_t volume_percent() const { return volume_; }
    bool volume_muted() const { return muted_; }

  private:
    bool send_net_cmd(const char *cmd, ui::String *out_resp) const;
    void save_audio_state() const;
    void save_brightness_state() const;
    void load_brightness_state();

    ui::String net_sock_path_;
    ui::String power_dir_;
    ui::String backlight_dir_;
    ui::String state_dir_;

    NetworkStatus net_;
    BatteryStatus bat_;
    int32_t brightness_;
    bool has_hw_backlight_;
    ui::String backlight_dev_path_;
    int32_t backlight_max_;
    int32_t volume_;
    bool muted_;
};

} // namespace desktop

#endif
