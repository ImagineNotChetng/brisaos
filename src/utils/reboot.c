#include <signal.h>
#include <stdio.h>

/* Asks PID 1 for a clean reboot (init handles SIGUSR2). */
int main(void) {
    printf("Requesting reboot...\n");
    fflush(stdout);
    if (kill(1, SIGUSR2) != 0) {
        perror("reboot");
        return 1;
    }
    return 0;
}
