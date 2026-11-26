#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/wait.h>
#include <unistd.h>

/* Checks whether a /proc entry name consists only of ASCII digits. */
static int is_pid_dir(const char *name) {
    if (!name || !*name) {
        return 0;
    }
    for (const char *p = name; *p; p++) {
        if (!isdigit((unsigned char)*p)) {
            return 0;
        }
    }
    return 1;
}

/* Scans /proc/<pid>/stat and returns the count of zombie ('Z') processes. */
static int count_zombies(void) {
    DIR *dir = opendir("/proc");
    if (!dir) {
        printf("[FAIL] Cannot open /proc\n");
        return -1;
    }

    int zombies = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (!is_pid_dir(entry->d_name)) {
            continue;
        }

        char path[512];
        snprintf(path, sizeof(path), "/proc/%s/stat", entry->d_name);
        FILE *f = fopen(path, "r");
        if (!f) {
            continue;
        }

        char line[512];
        if (fgets(line, sizeof(line), f)) {
            char *rparen = strrchr(line, ')');
            if (rparen && rparen[1] == ' ' && rparen[2] != '\0') {
                char state = rparen[2];
                if (state == 'Z') {
                    printf("[FAIL] Zombie process found: PID %s (%s)\n", entry->d_name, line);
                    zombies++;
                }
            }
        }
        fclose(f);
    }

    closedir(dir);
    return zombies;
}

int main(void) {
    printf("[TEST] Spawning orphan-creating children...\n");
    fflush(stdout);

    for (int i = 0; i < 3; i++) {
        pid_t child = fork();
        if (child < 0) {
            printf("[FAIL] fork() failed\n");
            fflush(stdout);
            reboot(RB_POWER_OFF);
            return 1;
        }
        if (child == 0) {
            pid_t grandchild = fork();
            if (grandchild == 0) {
                /* Outlive parent briefly so kernel reparents us to PID 1 before exit. */
                usleep(30000);
                _exit(0);
            }
            /* Exit immediately so grandchild becomes an orphan under PID 1. */
            _exit(0);
        }
        waitpid(child, NULL, 0);
    }

    /* Give orphans time to exit and PID 1 time to reap them. */
    usleep(300000);

    int zombies = count_zombies();
    if (zombies == 0) {
        printf("[PASS] No zombie processes in /proc/*/stat\n");
    } else {
        printf("[FAIL] Zombie check failed (count=%d)\n", zombies);
    }

    fflush(stdout);
    sync();
    reboot(RB_POWER_OFF);
    return zombies == 0 ? 0 : 1;
}
