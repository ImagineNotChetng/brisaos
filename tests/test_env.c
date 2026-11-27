#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>

/* Verifies that PID 1 configures /proc/sys/kernel/hostname and child env vars. */
int main(void) {
    int ok = 1;

    char hostname[65] = {0};
    FILE *f = fopen("/proc/sys/kernel/hostname", "r");
    if (!f || !fgets(hostname, sizeof(hostname), f)) {
        printf("[FAIL] Cannot read /proc/sys/kernel/hostname\n");
        ok = 0;
    } else {
        hostname[strcspn(hostname, "\r\n")] = '\0';
        if (strcmp(hostname, "winlinux") != 0) {
            printf("[FAIL] Unexpected hostname '%s'\n", hostname);
            ok = 0;
        }
    }
    if (f) {
        fclose(f);
    }

    const char *path = getenv("PATH");
    const char *home = getenv("HOME");
    const char *term = getenv("TERM");
    const char *xdg = getenv("XDG_RUNTIME_DIR");
    if (!path || strcmp(path, "/bin:/sbin:/usr/bin:/usr/sbin") != 0) {
        printf("[FAIL] Unexpected PATH='%s'\n", path ? path : "(null)");
        ok = 0;
    }
    if (!home || strcmp(home, "/root") != 0) {
        printf("[FAIL] Unexpected HOME='%s'\n", home ? home : "(null)");
        ok = 0;
    }
    if (!term || strcmp(term, "linux") != 0) {
        printf("[FAIL] Unexpected TERM='%s'\n", term ? term : "(null)");
        ok = 0;
    }
    struct stat xdg_st;
    if (!xdg || strcmp(xdg, "/run/user/0") != 0 || stat(xdg, &xdg_st) != 0 ||
        !S_ISDIR(xdg_st.st_mode) || (xdg_st.st_mode & 0777) != 0700) {
        printf("[FAIL] Unexpected XDG_RUNTIME_DIR='%s'\n", xdg ? xdg : "(null)");
        ok = 0;
    }

    if (ok) {
        printf("[PASS] Hostname and child environment verified\n");
    }
    fflush(stdout);
    sync();
    reboot(RB_POWER_OFF);
    return ok ? 0 : 1;
}
