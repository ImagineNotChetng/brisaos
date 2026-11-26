#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Sends the signal named in /etc/test_signal to PID 1 and waits for init to act. */
int main(void) {
    FILE *f = fopen("/etc/test_signal", "r");
    if (!f) {
        printf("[FAIL] Missing /etc/test_signal\n");
        fflush(stdout);
        return 1;
    }

    char name[32] = {0};
    if (!fgets(name, sizeof(name), f)) {
        fclose(f);
        printf("[FAIL] Empty /etc/test_signal\n");
        fflush(stdout);
        return 1;
    }
    fclose(f);

    name[strcspn(name, " \t\r\n")] = '\0';

    int sig = 0;
    if (strcmp(name, "SIGTERM") == 0) {
        sig = SIGTERM;
    } else if (strcmp(name, "SIGUSR1") == 0) {
        sig = SIGUSR1;
    } else if (strcmp(name, "SIGUSR2") == 0) {
        sig = SIGUSR2;
    } else if (strcmp(name, "SIGINT") == 0) {
        sig = SIGINT;
    } else {
        printf("[FAIL] Unknown signal '%s'\n", name);
        fflush(stdout);
        return 1;
    }

    printf("[TEST] Sending %s (%d) to PID 1...\n", name, sig);
    fflush(stdout);
    if (kill(1, sig) < 0) {
        printf("[FAIL] kill(1, %d) failed\n", sig);
        fflush(stdout);
        return 1;
    }

    /* Wait for PID 1 to power off or reboot the machine. */
    sleep(5);
    printf("[FAIL] PID 1 did not act on %s\n", name);
    fflush(stdout);
    return 1;
}
