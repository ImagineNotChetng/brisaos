#include <signal.h>
#include <stdio.h>
#include <unistd.h>

/* Verifies clean shutdown escalates from SIGTERM to SIGKILL for stubborn processes. */
int main(void) {
    pid_t stubborn = fork();
    if (stubborn == 0) {
        signal(SIGTERM, SIG_IGN);
        while (1) {
            sleep(10);
        }
    }

    if (stubborn < 0) {
        printf("[FAIL] fork() failed\n");
        fflush(stdout);
        return 1;
    }

    /* Give the stubborn child a moment to install SIG_IGN for SIGTERM. */
    usleep(50000);
    printf("[TEST] Triggering shutdown with stubborn process PID %d...\n", stubborn);
    fflush(stdout);
    kill(1, SIGTERM);

    sleep(10);
    return 0;
}
