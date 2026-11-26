#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

/* Reads a PID from a /run/<service>.pid file; returns -1 on failure. */
static pid_t read_pid_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return -1;
    }
    int pid = -1;
    if (fscanf(f, "%d", &pid) != 1) {
        pid = -1;
    }
    fclose(f);
    return (pid_t)pid;
}

/* Verifies that killing a supervised service causes init to restart it with a new PID. */
int main(void) {
    /* Wait briefly for the 'worker' service to start and write /run/worker.pid. */
    pid_t pid1 = -1;
    for (int i = 0; i < 20; i++) {
        pid1 = read_pid_file("/run/worker.pid");
        if (pid1 > 1) {
            break;
        }
        usleep(50000);
    }
    if (pid1 <= 1) {
        printf("[FAIL] worker service did not start\n");
        fflush(stdout);
        kill(1, SIGTERM);
        return 1;
    }

    printf("[TEST] Killing supervised worker PID %d...\n", (int)pid1);
    fflush(stdout);
    kill(pid1, SIGKILL);

    /* Wait up to 3s for backoff (1s) + restart with a new PID. */
    pid_t pid2 = -1;
    for (int i = 0; i < 30; i++) {
        usleep(100000);
        pid_t cur = read_pid_file("/run/worker.pid");
        if (cur > 1 && cur != pid1) {
            pid2 = cur;
            break;
        }
    }

    if (pid2 > 1 && pid2 != pid1) {
        printf("[PASS] Supervised worker restarted with new PID %d\n", (int)pid2);
    } else {
        printf("[FAIL] Supervised worker did not restart (pid1=%d, pid2=%d)\n",
               (int)pid1, (int)pid2);
    }

    fflush(stdout);
    kill(1, SIGTERM);
    sleep(5);
    return 0;
}
