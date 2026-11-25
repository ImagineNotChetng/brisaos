#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <unistd.h>

static void cmd_help(void) {
    printf("Available commands:\n");
    printf("  help      - Show this help message\n");
    printf("  clear     - Clear the screen\n");
    printf("  mem       - Show system RAM usage (/proc/meminfo)\n");
    printf("  reboot    - Restart the machine\n");
    printf("  poweroff  - Shut down the machine\n");
    printf("  exit      - Exit the shell\n");
}

static void cmd_clear(void) {
    /* ANSI escape codes: clear screen and move cursor to top-left */
    printf("\033[2J\033[H");
}

static void cmd_mem(void) {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) {
        printf("[ERR] Could not open /proc/meminfo\n");
        return;
    }

    char line[128];
    int count = 0;
    while (fgets(line, sizeof(line), f) && count < 5) {
        printf("  %s", line);
        count++;
    }
    fclose(f);
}

int main(void) {
    char input[256];

    printf("\nWinLinux Shell v0.1 - Type 'help' for commands.\n");

    while (1) {
        printf("winlinux> ");
        fflush(stdout);

        if (!fgets(input, sizeof(input), stdin)) {
            break;
        }

        /* Strip trailing newline characters */
        input[strcspn(input, "\r\n")] = '\0';

        /* Skip leading spaces */
        char *cmd = input;
        while (*cmd == ' ' || *cmd == '\t') {
            cmd++;
        }

        if (*cmd == '\0') {
            continue;
        } else if (strcmp(cmd, "help") == 0) {
            cmd_help();
        } else if (strcmp(cmd, "clear") == 0) {
            cmd_clear();
        } else if (strcmp(cmd, "mem") == 0) {
            cmd_mem();
        } else if (strcmp(cmd, "reboot") == 0) {
            printf("Rebooting...\n");
            fflush(stdout);
            sync();
            reboot(RB_AUTOBOOT);
        } else if (strcmp(cmd, "poweroff") == 0) {
            printf("Powering off...\n");
            fflush(stdout);
            sync();
            reboot(RB_POWER_OFF);
        } else if (strcmp(cmd, "exit") == 0) {
            break;
        } else {
            printf("Unknown command: '%s' (type 'help')\n", cmd);
        }
    }

    return 0;
}