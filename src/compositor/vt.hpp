#ifndef WINLINUX_COMPOSITOR_VT_HPP
#define WINLINUX_COMPOSITOR_VT_HPP

#include <stdint.h>

namespace comp {

/* Returns target VT number (1..6) for Ctrl+Alt+F1..F6, or 0 if not a VT switch shortcut. */
int vt_target_for_shortcut(uint16_t keycode, uint32_t gfx_modifiers);

/* Best-effort reset of a virtual terminal fd to KD_TEXT, K_UNICODE, and VT_AUTO. */
void vt_restore_terminal(int fd);

/* Manages a Linux virtual terminal (KD_GRAPHICS, K_OFF, VT_PROCESS) for the compositor. */
class VtSession {
  public:
    VtSession();
    ~VtSession();

    VtSession(const VtSession &) = delete;
    VtSession &operator=(const VtSession &) = delete;

    /* Attaches to vt_fd if it is a Linux virtual terminal (/dev/tty1..tty63).
     * Caller must install SIGUSR1/SIGUSR2 handlers before calling attach().
     * Returns true when VT management is active; sets *out_initially_active if non-null.
     */
    bool attach(int vt_fd, bool *out_initially_active = nullptr);

    /* Restores original keyboard, graphics, and VT modes and detaches. */
    void detach();

    bool active() const { return active_; }
    int fd() const { return fd_; }
    int vt_number() const { return vt_num_; }

    /* Requests the kernel to switch active virtual terminal to target_vt (1..63). */
    bool switch_to(int target_vt) const;

    /* Acknowledges a pending VT release (SIGUSR1) after DRM master is dropped. */
    void ack_release() const;

    /* Acknowledges a pending VT acquire (SIGUSR2) and re-asserts KD_GRAPHICS + K_OFF. */
    void ack_acquire() const;

  private:
    int fd_;
    int vt_num_;
    long saved_kbmode_;
    long saved_kdmode_;
    bool active_;
};

} // namespace comp

#endif
