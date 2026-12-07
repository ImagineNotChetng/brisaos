#include "loop.hpp"

#include <errno.h>
#include <sys/eventfd.h>
#include <sys/timerfd.h>
#include <unistd.h>

namespace ui {

namespace {

void ms_to_timespec(uint32_t ms, struct timespec *ts) {
    ts->tv_sec = static_cast<time_t>(ms / 1000u);
    ts->tv_nsec = static_cast<long>((ms % 1000u) * 1000000ul);
}

} // namespace

EventLoop::EventLoop()
    : wakeup_fd_(-1), ext_fd_(-1), next_id_(1), running_(false), quit_requested_(false),
      exit_code_(0), dispatching_(false) {
    wakeup_fd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
}

EventLoop::~EventLoop() {
    for (size_t i = 0; i < timers_.size(); i++) {
        if (timers_[i].fd >= 0) {
            close(timers_[i].fd);
            timers_[i].fd = -1;
        }
    }
    if (wakeup_fd_ >= 0) {
        close(wakeup_fd_);
        wakeup_fd_ = -1;
    }
}

uint64_t EventLoop::add_timer(uint32_t delay_ms, uint32_t interval_ms, Callback<void()> cb) {
    if (!cb) {
        return 0;
    }
    int tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (tfd < 0) {
        return 0;
    }

    struct itimerspec its;
    memset(&its, 0, sizeof(its));
    if (delay_ms == 0) {
        /* timerfd_settime disarms when it_value is all zero; use 1 ns for immediate expiry. */
        its.it_value.tv_nsec = 1;
    } else {
        ms_to_timespec(delay_ms, &its.it_value);
    }
    if (interval_ms > 0) {
        ms_to_timespec(interval_ms, &its.it_interval);
    }

    if (timerfd_settime(tfd, 0, &its, nullptr) != 0) {
        close(tfd);
        return 0;
    }

    TimerEntry entry;
    entry.id = next_id_++;
    entry.fd = tfd;
    entry.repeating = (interval_ms > 0);
    entry.canceled = false;
    entry.cb = ui::move(cb);
    uint64_t id = entry.id;
    if (!timers_.push_back(ui::move(entry))) {
        close(tfd);
        return 0;
    }
    return id;
}

bool EventLoop::cancel_timer(uint64_t id) {
    if (id == 0) {
        return false;
    }
    for (size_t i = 0; i < timers_.size(); i++) {
        if (timers_[i].id == id && !timers_[i].canceled) {
            timers_[i].canceled = true;
            timers_[i].cb.reset();
            if (timers_[i].fd >= 0) {
                close(timers_[i].fd);
                timers_[i].fd = -1;
            }
            if (!dispatching_) {
                timers_.erase(i);
            }
            return true;
        }
    }
    return false;
}

uint64_t EventLoop::add_fd(int fd, short events, Callback<void(short revents)> cb) {
    if (fd < 0 || !cb) {
        return 0;
    }
    FdEntry entry;
    entry.id = next_id_++;
    entry.fd = fd;
    entry.events = events;
    entry.removed = false;
    entry.cb = ui::move(cb);
    uint64_t id = entry.id;
    if (!fds_.push_back(ui::move(entry))) {
        return 0;
    }
    return id;
}

bool EventLoop::update_fd(uint64_t id, short events) {
    for (size_t i = 0; i < fds_.size(); i++) {
        if (fds_[i].id == id && !fds_[i].removed) {
            fds_[i].events = events;
            return true;
        }
    }
    return false;
}

bool EventLoop::remove_fd(uint64_t id) {
    if (id == 0) {
        return false;
    }
    for (size_t i = 0; i < fds_.size(); i++) {
        if (fds_[i].id == id && !fds_[i].removed) {
            fds_[i].removed = true;
            fds_[i].cb.reset();
            if (!dispatching_) {
                fds_.erase(i);
            }
            return true;
        }
    }
    return false;
}

bool EventLoop::post_idle(Callback<void()> cb) {
    if (!cb) {
        return false;
    }
    if (!idle_queue_.push_back(ui::move(cb))) {
        return false;
    }
    wake();
    return true;
}

void EventLoop::set_external_fd(int fd, Callback<bool(short *out_events)> before_poll,
                                Callback<void(short revents)> after_poll) {
    ext_fd_ = fd;
    before_poll_ = ui::move(before_poll);
    after_poll_ = ui::move(after_poll);
}

void EventLoop::clear_external_fd() {
    ext_fd_ = -1;
    before_poll_.reset();
    after_poll_.reset();
}

void EventLoop::quit(int exit_code) {
    exit_code_ = exit_code;
    quit_requested_ = true;
    wake();
}

size_t EventLoop::active_timer_count() const {
    size_t n = 0;
    for (size_t i = 0; i < timers_.size(); i++) {
        if (!timers_[i].canceled) {
            n++;
        }
    }
    return n;
}

size_t EventLoop::active_fd_count() const {
    size_t n = 0;
    for (size_t i = 0; i < fds_.size(); i++) {
        if (!fds_[i].removed) {
            n++;
        }
    }
    return n;
}

void EventLoop::wake() {
    if (wakeup_fd_ >= 0) {
        uint64_t one = 1;
        ssize_t ignored = write(wakeup_fd_, &one, sizeof(one));
        (void)ignored;
    }
}

void EventLoop::drain_wakeup() {
    if (wakeup_fd_ >= 0) {
        uint64_t val = 0;
        while (read(wakeup_fd_, &val, sizeof(val)) > 0) {
        }
    }
}

int EventLoop::drain_idle_queue() {
    int ran = 0;
    if (idle_queue_.empty()) {
        return 0;
    }
    Vec<Callback<void()>> batch = ui::move(idle_queue_);
    for (size_t i = 0; i < batch.size(); i++) {
        if (batch[i]) {
            batch[i]();
            ran++;
        }
        if (quit_requested_) {
            break;
        }
    }
    return ran;
}

void EventLoop::sweep_deleted() {
    size_t i = 0;
    while (i < timers_.size()) {
        if (timers_[i].canceled) {
            if (timers_[i].fd >= 0) {
                close(timers_[i].fd);
                timers_[i].fd = -1;
            }
            timers_.erase(i);
        } else {
            i++;
        }
    }
    i = 0;
    while (i < fds_.size()) {
        if (fds_[i].removed) {
            fds_.erase(i);
        } else {
            i++;
        }
    }
}

int EventLoop::step(int timeout_ms) {
    int dispatched = 0;

    dispatching_ = true;
    dispatched += drain_idle_queue();
    if (quit_requested_) {
        dispatching_ = false;
        sweep_deleted();
        return dispatched;
    }

    short ext_events = POLLIN;
    bool ext_prepared = false;
    if (ext_fd_ >= 0 && before_poll_) {
        ext_prepared = before_poll_(&ext_events);
        if (quit_requested_) {
            if (ext_prepared && after_poll_) {
                after_poll_(0);
            }
            dispatching_ = false;
            sweep_deleted();
            return dispatched;
        }
    }

    Vec<struct pollfd> pfds;
    Vec<uint64_t> fd_ids;
    Vec<uint64_t> timer_ids;

    int wake_idx = -1;
    int ext_idx = -1;
    if (wakeup_fd_ >= 0) {
        struct pollfd p = {wakeup_fd_, POLLIN, 0};
        wake_idx = static_cast<int>(pfds.size());
        pfds.push_back(p);
    }
    if (ext_fd_ >= 0 && ext_prepared) {
        struct pollfd p = {ext_fd_, ext_events, 0};
        ext_idx = static_cast<int>(pfds.size());
        pfds.push_back(p);
    }

    size_t fd_start = pfds.size();
    for (size_t i = 0; i < fds_.size(); i++) {
        if (!fds_[i].removed && fds_[i].fd >= 0) {
            struct pollfd p = {fds_[i].fd, fds_[i].events, 0};
            pfds.push_back(p);
            fd_ids.push_back(fds_[i].id);
        }
    }

    size_t timer_start = pfds.size();
    for (size_t i = 0; i < timers_.size(); i++) {
        if (!timers_[i].canceled && timers_[i].fd >= 0) {
            struct pollfd p = {timers_[i].fd, POLLIN, 0};
            pfds.push_back(p);
            timer_ids.push_back(timers_[i].id);
        }
    }

    /* If new idle work arrived during before_poll, do not block in poll(). */
    int effective_timeout = idle_queue_.empty() ? timeout_ms : 0;

    int rc = 0;
    if (!pfds.empty()) {
        do {
            rc = poll(pfds.data(), static_cast<nfds_t>(pfds.size()), effective_timeout);
        } while (rc < 0 && errno == EINTR && !quit_requested_);
    }

    if (ext_prepared && after_poll_) {
        short revents = (rc > 0 && ext_idx >= 0) ? pfds[static_cast<size_t>(ext_idx)].revents : 0;
        after_poll_(revents);
        if (revents != 0) {
            dispatched++;
        }
    }

    if (rc < 0 && errno != EINTR) {
        dispatching_ = false;
        sweep_deleted();
        return -1;
    }

    if (rc > 0) {
        if (wake_idx >= 0 && (pfds[static_cast<size_t>(wake_idx)].revents & POLLIN)) {
            drain_wakeup();
        }

        for (size_t i = 0; i < fd_ids.size() && !quit_requested_; i++) {
            short revents = pfds[fd_start + i].revents;
            if (revents == 0) {
                continue;
            }
            uint64_t id = fd_ids[i];
            for (size_t j = 0; j < fds_.size(); j++) {
                if (fds_[j].id == id && !fds_[j].removed && fds_[j].cb) {
                    Callback<void(short)> cb = fds_[j].cb;
                    cb(revents);
                    dispatched++;
                    break;
                }
            }
        }

        for (size_t i = 0; i < timer_ids.size() && !quit_requested_; i++) {
            short revents = pfds[timer_start + i].revents;
            if ((revents & POLLIN) == 0) {
                continue;
            }
            uint64_t id = timer_ids[i];
            for (size_t j = 0; j < timers_.size(); j++) {
                if (timers_[j].id == id && !timers_[j].canceled && timers_[j].fd >= 0) {
                    uint64_t expirations = 0;
                    ssize_t n = read(timers_[j].fd, &expirations, sizeof(expirations));
                    if (n != static_cast<ssize_t>(sizeof(expirations)) || expirations == 0) {
                        break;
                    }
                    Callback<void()> cb = timers_[j].cb;
                    if (!timers_[j].repeating) {
                        timers_[j].canceled = true;
                        timers_[j].cb.reset();
                        close(timers_[j].fd);
                        timers_[j].fd = -1;
                    }
                    if (cb) {
                        cb();
                        dispatched++;
                    }
                    break;
                }
            }
        }
    }

    if (!quit_requested_) {
        dispatched += drain_idle_queue();
    }

    dispatching_ = false;
    sweep_deleted();
    return dispatched;
}

int EventLoop::run() {
    running_ = true;
    quit_requested_ = false;
    while (!quit_requested_) {
        int rc = step(-1);
        if (rc < 0) {
            break;
        }
    }
    drain_wakeup();
    quit_requested_ = false;
    running_ = false;
    return exit_code_;
}

} // namespace ui
