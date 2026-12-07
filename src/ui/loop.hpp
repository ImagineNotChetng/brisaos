#ifndef WINLINUX_UI_LOOP_HPP
#define WINLINUX_UI_LOOP_HPP

#include "base.hpp"

#include <poll.h>
#include <stddef.h>
#include <stdint.h>

namespace ui {

/* Single-threaded poll/timerfd event loop that sleeps at ~0% CPU when idle. */
class EventLoop {
  public:
    EventLoop();
    ~EventLoop();

    EventLoop(const EventLoop &) = delete;
    EventLoop &operator=(const EventLoop &) = delete;

    /* Schedules a one-shot (interval_ms == 0) or repeating timer. Returns id > 0 on success. */
    uint64_t add_timer(uint32_t delay_ms, uint32_t interval_ms, Callback<void()> cb);

    /* Cancels a timer by id (safe to call from inside a timer callback). */
    bool cancel_timer(uint64_t id);

    /* Watches a file descriptor for poll events. Returns watch id > 0 on success. */
    uint64_t add_fd(int fd, short events, Callback<void(short revents)> cb);

    /* Updates requested poll events on an existing fd watch. */
    bool update_fd(uint64_t id, short events);

    /* Removes an fd watch (does not close the fd; safe to call from inside callbacks). */
    bool remove_fd(uint64_t id);

    /* Queues a one-shot callback to execute on the next loop iteration and wakes poll(). */
    bool post_idle(Callback<void()> cb);

    /* Attaches an external prepared fd (e.g. wl_display_get_fd with prepare_read/read_events). */
    void set_external_fd(int fd, Callback<bool(short *out_events)> before_poll,
                         Callback<void(short revents)> after_poll);

    /* Clears the external fd hook. */
    void clear_external_fd();

    /* Runs until quit() is called; returns exit_code(). */
    int run();

    /* Executes one bounded poll + dispatch step. Returns dispatched event count or -1 on error. */
    int step(int timeout_ms);

    void quit(int exit_code = 0);
    bool running() const { return running_; }
    int exit_code() const { return exit_code_; }

    size_t active_timer_count() const;
    size_t active_fd_count() const;

  private:
    struct TimerEntry {
        uint64_t id;
        int fd;
        bool repeating;
        bool canceled;
        Callback<void()> cb;
    };

    struct FdEntry {
        uint64_t id;
        int fd;
        short events;
        bool removed;
        Callback<void(short)> cb;
    };

    void wake();
    void drain_wakeup();
    int drain_idle_queue();
    void sweep_deleted();

    int wakeup_fd_;
    int ext_fd_;
    uint64_t next_id_;
    bool running_;
    bool quit_requested_;
    int exit_code_;
    bool dispatching_;

    Vec<TimerEntry> timers_;
    Vec<FdEntry> fds_;
    Vec<Callback<void()>> idle_queue_;
    Callback<bool(short *)> before_poll_;
    Callback<void(short)> after_poll_;
};

} // namespace ui

#endif
