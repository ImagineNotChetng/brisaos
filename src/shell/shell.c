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

struct shell_state {
    int last_status;
    int should_exit;
    int power_sig;
};

static void cmd_help(void) {
    printf("Available commands:\n");
    printf("  help          - Show this help message\n");
    printf("  clear         - Clear the screen\n");
    printf("  mem           - Show system RAM usage (/proc/meminfo)\n");
    printf("  uptime        - Show time since boot (/proc/uptime)\n");
    printf("  ls [path]     - List directory contents (default: /)\n");
    printf("  cat [file...] - Print file contents or standard input\n");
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

static int copy_stream(FILE *in) {
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, stdout) != n) {
            return 1;
        }
    }
    return ferror(in) ? 1 : 0;
}

static int cmd_cat(size_t argc, char *const argv[]) {
    if (argc <= 1) {
        return copy_stream(stdin);
    }

    int rc = 0;
    for (size_t i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-") == 0) {
            if (copy_stream(stdin) != 0) {
                rc = 1;
            }
            continue;
        }
        FILE *f = fopen(argv[i], "r");
        if (!f) {
            fprintf(stderr, "[ERR] Cannot open file: %s\n", argv[i]);
            rc = 1;
            continue;
        }
        if (copy_stream(f) != 0) {
            rc = 1;
        }
        fclose(f);
    }
    return rc;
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

static int is_builtin_cmd(const char *name) {
    static const char *const builtins[] = {
        "help", "clear", "mem", "uptime", "ls", "cat",
        "env", "export", "unset", "reboot", "poweroff", "exit",
    };
    for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); i++) {
        if (strcmp(name, builtins[i]) == 0) {
            return 1;
        }
    }
    return 0;
}

static int run_builtin_cmd(const struct sh_cmd *cmd, void *userdata) {
    struct shell_state *state = userdata;
    const char *name = cmd->argv[0];
    const char *arg = cmd->argc > 1 ? cmd->argv[1] : NULL;

    if (strcmp(name, "help") == 0) {
        cmd_help();
        return 0;
    }
    if (strcmp(name, "clear") == 0) {
        cmd_clear();
        return 0;
    }
    if (strcmp(name, "mem") == 0) {
        cmd_mem();
        return 0;
    }
    if (strcmp(name, "uptime") == 0) {
        cmd_uptime();
        return 0;
    }
    if (strcmp(name, "ls") == 0) {
        return cmd_ls(arg ? arg : "/");
    }
    if (strcmp(name, "cat") == 0) {
        return cmd_cat(cmd->argc, cmd->argv);
    }
    if (strcmp(name, "env") == 0) {
        return cmd_env();
    }
    if (strcmp(name, "export") == 0) {
        return cmd_export(cmd->argc, cmd->argv);
    }
    if (strcmp(name, "unset") == 0) {
        return cmd_unset(cmd->argc, cmd->argv);
    }
    if (strcmp(name, "reboot") == 0) {
        printf("Requesting reboot...\n");
        fflush(stdout);
        state->should_exit = 1;
        state->power_sig = SIGUSR2;
        return 0;
    }
    if (strcmp(name, "poweroff") == 0) {
        printf("Requesting poweroff...\n");
        fflush(stdout);
        state->should_exit = 1;
        state->power_sig = SIGTERM;
        return 0;
    }
    if (strcmp(name, "exit") == 0) {
        state->should_exit = 1;
        return state->last_status;
    }
    return 127;
}

int main(void) {
    char *input = NULL;
    size_t input_cap = 0;
    struct shell_state state = { .last_status = 0, .should_exit = 0, .power_sig = 0 };

    printf("\nWinLinux Shell v0.4 - Type 'help' for commands.\n");

    while (!state.should_exit) {
        printf("winlinux> ");
        fflush(stdout);

        ssize_t nread = getline(&input, &input_cap, stdin);
        if (nread < 0) {
            break;
        }

        struct sh_pipeline pl;
        struct sh_expand_ctx ctx = {
            .last_status = state.last_status,
            .expand_vars = 1,
            .getenv_fn = NULL,
        };
        char err[128];
        if (sh_parse_pipeline(input, &pl, &ctx, err, sizeof(err)) < 0) {
            printf("[ERR] Syntax error: %s\n", err[0] ? err : "invalid input");
            state.last_status = 2;
            continue;
        }

        if (pl.count > 0) {
            state.last_status = sh_exec_pipeline(&pl, is_builtin_cmd, run_builtin_cmd, &state);
        }

        sh_free_pipeline(&pl);
    }

    free(input);
    if (state.power_sig != 0) {
        kill(1, state.power_sig);
    }
    return state.last_status;
}
