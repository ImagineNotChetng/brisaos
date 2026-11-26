#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* Reads a PID from /run/<name>.pid; returns -1 on error. */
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

/* Extracts session ID and controlling tty_nr from /proc/<pid>/stat. */
static int read_proc_tty(pid_t pid, int *out_sid, int *out_tty_nr) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) {
        return -1;
    }

    char line[512];
    int ok = 0;
    if (fgets(line, sizeof(line), f)) {
        char *rparen = strrchr(line, ')');
        if (rparen) {
            char state = 0;
            int ppid = 0, pgrp = 0, sid = 0, tty_nr = 0;
            if (sscanf(rparen + 2, "%c %d %d %d %d", &state, &ppid, &pgrp, &sid, &tty_nr) == 5) {
                *out_sid = sid;
                *out_tty_nr = tty_nr;
                ok = 1;
            }
        }
    }
    fclose(f);
    return ok ? 0 : -1;
}

/* Verifies tty1, tty2, tty3, and ttyS0 each have an independent shell session & tty. */
int main(void) {
    const char *pid_files[4] = {
        "/run/tty1.pid",
        "/run/tty2.pid",
        "/run/tty3.pid",
        "/run/ttyS0.pid",
    };

    /* Wait briefly for all console services to start and write PID files. */
    usleep(300000);

    pid_t pids[4];
    int sids[4];
    int ttys[4];
    int ok = 1;

    for (int i = 0; i < 4; i++) {
        pids[i] = read_pid_file(pid_files[i]);
        if (pids[i] <= 1 || read_proc_tty(pids[i], &sids[i], &ttys[i]) < 0) {
            printf("[FAIL] Missing or dead console service: %s (pid=%d)\n",
                   pid_files[i], (int)pids[i]);
            ok = 0;
            continue;
        }
        if (ttys[i] == 0 || sids[i] != (int)pids[i]) {
            printf("[FAIL] %s pid=%d has sid=%d tty_nr=%d\n",
                   pid_files[i], (int)pids[i], sids[i], ttys[i]);
            ok = 0;
        }
    }

    if (ok) {
        for (int i = 0; i < 4; i++) {
            for (int j = i + 1; j < 4; j++) {
                if (pids[i] == pids[j] || sids[i] == sids[j] || ttys[i] == ttys[j]) {
                    printf("[FAIL] Consoles %d and %d share pid/sid/tty\n", i, j);
                    ok = 0;
                }
            }
        }
    }

    if (ok) {
        printf("[PASS] Independent sessions and ttys verified for tty1..tty3 and ttyS0\n");
    }

    fflush(stdout);
    kill(1, SIGTERM);
    sleep(5);
    return ok ? 0 : 1;
}
