#include <signal.h>
#include <stdio.h>

/* Asks PID 1 for a clean poweroff (init handles SIGTERM). */
int main(void) {
    printf("Requesting poweroff...\n");
    fflush(stdout);
    if (kill(1, SIGTERM) != 0) {
        perror("poweroff");
        return 1;
    }
    return 0;
}
