#define _POSIX_C_SOURCE 200809L

#include "exec.h"
#include "parser.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern char **environ;

static void cmd_help(void) {
    printf("Available commands:\n");
    printf("  help          - Show this help message\n");
    printf("  clear         - Clear the screen\n");
    printf("  mem           - Show system RAM usage (/proc/meminfo)\n");
    printf("  uptime        - Show time since boot (/proc/uptime)\n");
    printf("  ls [path]     - List directory contents (default: /)\n");
    printf("  cat <file>    - Print file contents\n");
    printf("  export [K=V]  - Set or display environment variables\n");
    printf("  unset <VAR>   - Remove environment variables\n");
    printf("  env           - Print current environment variables\n");
    printf("  reboot        - Restart the machine\n");
    printf("  poweroff      - Shut down the machine\n");
    printf("  exit          - Exit the shell\n");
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

static void cmd_uptime(void) {
    FILE *f = fopen("/proc/uptime", "r");
    if (!f) {
        printf("[ERR] Could not open /proc/uptime\n");
        return;
    }

    double up_sec = 0.0;
    if (fscanf(f, "%lf", &up_sec) == 1) {
        printf("  Uptime: %.2f seconds\n", up_sec);
    }
    fclose(f);
}

static int cmd_ls(const char *path) {
    DIR *dir = opendir(path);
    if (!dir) {
        printf("[ERR] Cannot open directory: %s\n", path);
        return 1;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        char full_path[512];
        snprintf(full_path, sizeof(full_path), "%s/%s", path, entry->d_name);

        struct stat st;
        if (stat(full_path, &st) == 0 && S_ISDIR(st.st_mode)) {
            printf("  %s/\n", entry->d_name);
        } else {
            printf("  %s\n", entry->d_name);
        }
    }
    closedir(dir);
    return 0;
}

static int cmd_cat(const char *path) {
    if (!path) {
        printf("Usage: cat <file>\n");
        return 1;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        printf("[ERR] Cannot open file: %s\n", path);
        return 1;
    }

    char buf[256];
    while (fgets(buf, sizeof(buf), f)) {
        printf("%s", buf);
    }
    printf("\n");
    fclose(f);
    return 0;
}

static int is_valid_var_name(const char *s, size_t len) {
    if (!s || len == 0 || (!isalpha((unsigned char)s[0]) && s[0] != '_')) {
        return 0;
    }
    for (size_t i = 1; i < len; i++) {
        if (!isalnum((unsigned char)s[i]) && s[i] != '_') {
            return 0;
        }
    }
    return 1;
}

static int cmd_env(void) {
    if (!environ) {
        return 0;
    }
    for (char **e = environ; *e != NULL; e++) {
        printf("%s\n", *e);
    }
    return 0;
}

static int cmd_export(size_t argc, char *const argv[]) {
    if (argc <= 1) {
        if (environ) {
            for (char **e = environ; *e != NULL; e++) {
                printf("export %s\n", *e);
            }
        }
        return 0;
    }

    int rc = 0;
    for (size_t i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *eq = strchr(arg, '=');
        size_t name_len = eq ? (size_t)(eq - arg) : strlen(arg);
        if (!is_valid_var_name(arg, name_len)) {
            fprintf(stderr, "[ERR] export: invalid identifier '%s'\n", arg);
            rc = 1;
            continue;
        }
        if (eq) {
            char *name = malloc(name_len + 1);
            if (!name) {
                return 1;
            }
            memcpy(name, arg, name_len);
            name[name_len] = '\0';
            if (setenv(name, eq + 1, 1) < 0) {
                fprintf(stderr, "[ERR] setenv(%s) failed: %s\n", name, strerror(errno));
                rc = 1;
            }
            free(name);
        }
    }
    return rc;
}

static int cmd_unset(size_t argc, char *const argv[]) {
    int rc = 0;
    for (size_t i = 1; i < argc; i++) {
        if (!is_valid_var_name(argv[i], strlen(argv[i]))) {
            fprintf(stderr, "[ERR] unset: invalid identifier '%s'\n", argv[i]);
            rc = 1;
            continue;
        }
        if (unsetenv(argv[i]) < 0) {
            fprintf(stderr, "[ERR] unsetenv(%s) failed: %s\n", argv[i], strerror(errno));
            rc = 1;
        }
    }
    return rc;
}

int main(void) {
    char *input = NULL;
    size_t input_cap = 0;
    int last_status = 0;

    printf("\nWinLinux Shell v0.4 - Type 'help' for commands.\n");

    while (1) {
        printf("winlinux> ");
        fflush(stdout);

        ssize_t nread = getline(&input, &input_cap, stdin);
        if (nread < 0) {
            break;
        }

        struct sh_tokens tokens;
        struct sh_expand_ctx ctx = { .last_status = last_status, .expand_vars = 1, .getenv_fn = NULL };
        char err[128];
        if (sh_tokenize_with_ctx(input, &tokens, &ctx, err, sizeof(err)) < 0) {
            printf("[ERR] Syntax error: %s\n", err[0] ? err : "invalid input");
            last_status = 2;
            continue;
        }

        if (tokens.count == 0) {
            sh_free_tokens(&tokens);
            continue;
        }

        const char *cmd = tokens.items[0];
        const char *arg = tokens.count > 1 ? tokens.items[1] : NULL;

        if (strcmp(cmd, "help") == 0) {
            cmd_help();
            last_status = 0;
        } else if (strcmp(cmd, "clear") == 0) {
            cmd_clear();
            last_status = 0;
        } else if (strcmp(cmd, "mem") == 0) {
            cmd_mem();
            last_status = 0;
        } else if (strcmp(cmd, "uptime") == 0) {
            cmd_uptime();
            last_status = 0;
        } else if (strcmp(cmd, "ls") == 0) {
            last_status = cmd_ls(arg ? arg : "/");
        } else if (strcmp(cmd, "cat") == 0) {
            last_status = cmd_cat(arg);
        } else if (strcmp(cmd, "env") == 0) {
            last_status = cmd_env();
        } else if (strcmp(cmd, "export") == 0) {
            last_status = cmd_export(tokens.count, tokens.items);
        } else if (strcmp(cmd, "unset") == 0) {
            last_status = cmd_unset(tokens.count, tokens.items);
        } else if (strcmp(cmd, "reboot") == 0) {
            printf("Requesting reboot...\n");
            fflush(stdout);
            sh_free_tokens(&tokens);
            kill(1, SIGUSR2);
            break;
        } else if (strcmp(cmd, "poweroff") == 0) {
            printf("Requesting poweroff...\n");
            fflush(stdout);
            sh_free_tokens(&tokens);
            kill(1, SIGTERM);
            break;
        } else if (strcmp(cmd, "exit") == 0) {
            sh_free_tokens(&tokens);
            break;
        } else {
            last_status = sh_exec_external(tokens.items);
        }

        sh_free_tokens(&tokens);
    }

    free(input);
    return last_status;
}