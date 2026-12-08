#ifndef WINLINUX_DESKTOP_NOTIFY_STORE_HPP
#define WINLINUX_DESKTOP_NOTIFY_STORE_HPP

#include "base.hpp"

#include <stddef.h>
#include <stdint.h>
#include <time.h>

namespace desktop {

enum class NotifyUrgency : uint8_t {
    Low = 0,
    Normal = 1,
    Critical = 2,
};

struct Notification {
    uint32_t id = 0;
    ui::String app_name;
    ui::String icon_name;
    ui::String summary;
    ui::String body;
    NotifyUrgency urgency = NotifyUrgency::Normal;
    uint64_t created_ms = 0;
    uint64_t expire_ms = 0; /* 0 = no auto-dismiss */
    time_t created_epoch = 0;
    bool toast_visible = true;
    bool read = false;
};

/* In-memory notification history, unread badge tracking, DND, and toast expiration. */
class NotificationStore {
  public:
    static constexpr size_t MAX_HISTORY = 64;
    static constexpr uint32_t DEFAULT_TIMEOUT_MS = 5000u;

    NotificationStore();

    uint32_t push(const char *app_name, const char *icon_name, const char *summary,
                  const char *body, NotifyUrgency urgency, int32_t timeout_ms, uint64_t now_ms);
    bool dismiss_toast(uint32_t id);
    bool remove(uint32_t id);
    void clear_all();
    void mark_all_read();

    /* Hides active toasts whose expire_ms <= now_ms; returns true if anything changed. */
    bool expire_due(uint64_t now_ms);
    /* Returns earliest active toast expire_ms (0 if none pending). */
    uint64_t next_expire_ms() const;

    void set_dnd(bool dnd);
    bool dnd() const { return dnd_; }

    size_t count() const { return items_.size(); }
    const ui::Vec<Notification> &items() const { return items_; }
    int32_t unread_count() const;
    size_t active_toast_count() const;

    ui::Callback<void()> on_changed;

  private:
    ui::Vec<Notification> items_;
    uint32_t next_id_;
    bool dnd_;
};

/* Non-blocking Unix domain socket server accepting NOTIFY/CLOSE/CLEAR/COUNT commands. */
class NotifyServer {
  public:
    NotifyServer();
    ~NotifyServer();

    NotifyServer(const NotifyServer &) = delete;
    NotifyServer &operator=(const NotifyServer &) = delete;

    bool listen(const char *socket_path);
    void close();
    int fd() const { return listen_fd_; }
    const ui::String &socket_path() const { return sock_path_; }

    /* Accepts pending connections and dispatches commands into store. Returns handled count. */
    size_t handle_readable(NotificationStore &store, uint64_t now_ms);

    /* Parses and executes one command line directly into store (also used by unit tests). */
    static ui::String execute_line(const char *line, NotificationStore &store, uint64_t now_ms);

  private:
    int listen_fd_;
    ui::String sock_path_;
};

/* Returns default notification socket path ($XDG_RUNTIME_DIR/notify.sock or /tmp/winlinux-notify.sock). */
ui::String default_notify_socket_path();

} // namespace desktop

#endif
