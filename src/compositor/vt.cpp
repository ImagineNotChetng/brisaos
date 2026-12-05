#include "vt.hpp"

#include "keymap.h"

#include <linux/input-event-codes.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <signal.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace comp {

namespace {

constexpr unsigned int TTY_MAJOR = 4u;
constexpr unsigned int VT_MINOR_MIN = 1u;
constexpr unsigned int VT_MINOR_MAX = 63u;

bool is_linux_vt_fd(int fd, int *out_vt_num) {
    if (fd < 0) {
        return false;
    }
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISCHR(st.st_mode)) {
        return false;
    }
    unsigned int maj = major(st.st_rdev);
    unsigned int min = minor(st.st_rdev);
    if (maj != TTY_MAJOR || min < VT_MINOR_MIN || min > VT_MINOR_MAX) {
        return false;
    }
    if (out_vt_num) {
        *out_vt_num = static_cast<int>(min);
    }
    return true;
}

} // namespace

int vt_target_for_shortcut(uint16_t keycode, uint32_t gfx_modifiers) {
    uint32_t relevant = gfx_modifiers & (GFX_MOD_SHIFT | GFX_MOD_CTRL | GFX_MOD_ALT | GFX_MOD_SUPER);
    if (relevant != (GFX_MOD_CTRL | GFX_MOD_ALT)) {
        return 0;
    }
    switch (keycode) {
    case KEY_F1:
        return 1;
    case KEY_F2:
        return 2;
    case KEY_F3:
        return 3;
    case KEY_F4:
        return 4;
    case KEY_F5:
        return 5;
    case KEY_F6:
        return 6;
    default:
        return 0;
    }
}

void vt_restore_terminal(int fd) {
    if (!is_linux_vt_fd(fd, nullptr)) {
        return;
    }
    struct vt_mode mode;
    memset(&mode, 0, sizeof(mode));
    mode.mode = VT_AUTO;
    ioctl(fd, VT_SETMODE, &mode);
    ioctl(fd, KDSKBMODE, K_UNICODE);
    ioctl(fd, KDSETMODE, KD_TEXT);
}

VtSession::VtSession()
    : fd_(-1), vt_num_(0), saved_kbmode_(K_UNICODE), saved_kdmode_(KD_TEXT), active_(false) {}

VtSession::~VtSession() {
    detach();
}

bool VtSession::attach(int vt_fd, bool *out_initially_active) {
    detach();
    if (out_initially_active) {
        *out_initially_active = true;
    }

    int vt_num = 0;
    if (!is_linux_vt_fd(vt_fd, &vt_num)) {
        return false;
    }

    long kbmode = 0;
    long kdmode = 0;
    if (ioctl(vt_fd, KDGKBMODE, &kbmode) < 0 || ioctl(vt_fd, KDGETMODE, &kdmode) < 0) {
        return false;
    }

    struct vt_stat vst;
    memset(&vst, 0, sizeof(vst));
    bool initially_active = true;
    if (ioctl(vt_fd, VT_GETSTATE, &vst) == 0) {
        initially_active = (vst.v_active == vt_num);
    }

    if (ioctl(vt_fd, KDSKBMODE, K_OFF) < 0) {
        return false;
    }
    if (ioctl(vt_fd, KDSETMODE, KD_GRAPHICS) < 0) {
        ioctl(vt_fd, KDSKBMODE, kbmode);
        return false;
    }

    struct vt_mode mode;
    memset(&mode, 0, sizeof(mode));
    mode.mode = VT_PROCESS;
    mode.waitv = 0;
    mode.relsig = SIGUSR1;
    mode.acqsig = SIGUSR2;
    mode.frsig = 0;
    if (ioctl(vt_fd, VT_SETMODE, &mode) < 0) {
        ioctl(vt_fd, KDSETMODE, kdmode);
        ioctl(vt_fd, KDSKBMODE, kbmode);
        return false;
    }

    fd_ = vt_fd;
    vt_num_ = vt_num;
    saved_kbmode_ = kbmode;
    saved_kdmode_ = kdmode;
    active_ = true;
    if (out_initially_active) {
        *out_initially_active = initially_active;
    }
    return true;
}

void VtSession::detach() {
    if (!active_ || fd_ < 0) {
        active_ = false;
        fd_ = -1;
        vt_num_ = 0;
        return;
    }
    struct vt_mode mode;
    memset(&mode, 0, sizeof(mode));
    mode.mode = VT_AUTO;
    ioctl(fd_, VT_SETMODE, &mode);
    ioctl(fd_, KDSKBMODE, saved_kbmode_);
    ioctl(fd_, KDSETMODE, saved_kdmode_);
    active_ = false;
    fd_ = -1;
    vt_num_ = 0;
}

bool VtSession::switch_to(int target_vt) const {
    if (!active_ || fd_ < 0 || target_vt < static_cast<int>(VT_MINOR_MIN) ||
        target_vt > static_cast<int>(VT_MINOR_MAX) || target_vt == vt_num_) {
        return false;
    }
    return ioctl(fd_, VT_ACTIVATE, target_vt) == 0;
}

void VtSession::ack_release() const {
    if (!active_ || fd_ < 0) {
        return;
    }
    ioctl(fd_, VT_RELDISP, 1);
}

void VtSession::ack_acquire() const {
    if (!active_ || fd_ < 0) {
        return;
    }
    ioctl(fd_, VT_RELDISP, VT_ACKACQ);
    ioctl(fd_, KDSKBMODE, K_OFF);
    ioctl(fd_, KDSETMODE, KD_GRAPHICS);
}

} // namespace comp
