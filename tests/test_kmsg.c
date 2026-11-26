#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

/* Reads /dev/kmsg non-blockingly and verifies [INIT] messages exist in kernel log. */
int main(void) {
    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        printf("[FAIL] Cannot open /dev/kmsg: %s\n", strerror(errno));
        fflush(stdout);
        reboot(RB_POWER_OFF);
        return 1;
    }

    int found = 0;
    char buf[1024];
    while (1) {
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            }
            if (errno == EPIPE) {
                /* Record overwritten in ring buffer; continue reading next record. */
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        buf[n] = '\0';
        if (strstr(buf, "[INIT]") != NULL) {
            found = 1;
            break;
        }
    }
    close(fd);

    if (found) {
        printf("[PASS] [INIT] messages found in /dev/kmsg\n");
    } else {
        printf("[FAIL] No [INIT] messages found in /dev/kmsg\n");
    }

    fflush(stdout);
    sync();
    reboot(RB_POWER_OFF);
    return found ? 0 : 1;
}
