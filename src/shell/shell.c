#define _POSIX_C_SOURCE 200809L

#include "exec.h"
#include "lineedit.h"
#include "parser.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

#define HISTORY_MAX 256
#define MAX_JOBS 64

struct sh_job {
    int id;
    pid_t pgid;
    pid_t last_pid;
    char *cmd;
    int running;
};

struct shell_state {
    int last_status;
    int should_exit;
    int power_sig;
    int job_control;
    char *history[HISTORY_MAX];
    size_t history_count;
    struct sh_job jobs[MAX_JOBS];
    int next_job_id;
    int pos_argc;
    char *const *pos_argv;
};

static volatile sig_atomic_t sigint_flag = 0;

static void handle_sigint(int sig) {
    (void)sig;
    sigint_flag = 1;
}

static void setup_shell_signals(void) {
    if (!isatty(STDIN_FILENO)) {
        return;
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_IGN;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGQUIT, &sa, NULL);
    sigaction(SIGTSTP, &sa, NULL);
    sigaction(SIGTTIN, &sa, NULL);
    sigaction(SIGTTOU, &sa, NULL);

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    /* No SA_RESTART so Ctrl+C interrupts getline()/read() at the prompt. */
    sigaction(SIGINT, &sa, NULL);

    pid_t pid = getpid();
    if (getpgrp() != pid) {
        setpgid(0, 0);
    }
    tcsetpgrp(STDIN_FILENO, getpgrp());
}

static void add_bg_job(struct shell_state *state, pid_t pgid, pid_t last_pid, const char *cmd) {
    for (size_t i = 0; i < MAX_JOBS; i++) {
        if (!state->jobs[i].running) {
            free(state->jobs[i].cmd);
            state->jobs[i].id = ++state->next_job_id;
            state->jobs[i].pgid = pgid;
            state->jobs[i].last_pid = last_pid;
            state->jobs[i].cmd = strdup(cmd ? cmd : "");
            state->jobs[i].running = 1;
            printf("[%d] %d\n", state->jobs[i].id, (int)last_pid);
            fflush(stdout);
            return;
        }
    }
    printf("[bg] %d\n", (int)last_pid);
}

static void reap_bg_jobs(struct shell_state *state, int announce) {
    while (1) {
        int status = 0;
        pid_t reaped = waitpid(-1, &status, WNOHANG);
        if (reaped <= 0) {
            break;
        }
        for (size_t i = 0; i < MAX_JOBS; i++) {
            if (state->jobs[i].running && state->jobs[i].last_pid == reaped) {
                state->jobs[i].running = 0;
                if (announce) {
                    printf("[%d] Done  %s\n", state->jobs[i].id,
                           state->jobs[i].cmd ? state->jobs[i].cmd : "");
                }
                free(state->jobs[i].cmd);
                state->jobs[i].cmd = NULL;
                break;
            }
        }
    }
}

static void free_bg_jobs(struct shell_state *state) {
    for (size_t i = 0; i < MAX_JOBS; i++) {
        free(state->jobs[i].cmd);
        state->jobs[i].cmd = NULL;
        state->jobs[i].running = 0;
    }
}

static void history_add(struct shell_state *state, const char *line) {
    if (!line) {
        return;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
        len--;
    }
    size_t non_ws = 0;
    for (size_t i = 0; i < len; i++) {
        if (line[i] != ' ' && line[i] != '\t') {
            non_ws = 1;
            break;
        }
    }
    if (!non_ws) {
        return;
    }

    char *copy = malloc(len + 1);
    if (!copy) {
        return;
    }
    memcpy(copy, line, len);
    copy[len] = '\0';

    if (state->history_count >= HISTORY_MAX) {
        free(state->history[0]);
        memmove(&state->history[0], &state->history[1],
                (HISTORY_MAX - 1) * sizeof(state->history[0]));
        state->history_count = HISTORY_MAX - 1;
    }
    state->history[state->history_count++] = copy;
}

static void history_free(struct shell_state *state) {
    for (size_t i = 0; i < state->history_count; i++) {
        free(state->history[i]);
        state->history[i] = NULL;
    }
    state->history_count = 0;
}

static void cmd_help(void) {
    printf("Available commands:\n");
    printf("  help          - Show this help message\n");
    printf("  clear         - Clear the screen\n");
    printf("  mem           - Show system RAM usage (/proc/meminfo)\n");
    printf("  uptime        - Show time since boot (/proc/uptime)\n");
    printf("  ls [path]     - List directory contents (default: /)\n");
    printf("  cat [file...] - Print file contents or standard input\n");
    printf("  cd [dir]      - Change working directory\n");
    printf("  pwd           - Print working directory\n");
    printf("  history       - Show command history\n");
    printf("  jobs          - List running background jobs\n");
    printf("  fg [id]       - Bring a background job to foreground\n");
    printf("  export [K=V]  - Set or display environment variables\n");
    printf("  unset <VAR>   - Remove environment variables\n");
    printf("  env           - Print current environment variables\n");
    printf("  reboot        - Restart the machine\n");
    printf("  poweroff      - Shut down the machine\n");
    printf("  exit [code]   - Exit the shell\n");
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

static int cmd_pwd(void) {
    char buf[1024];
    if (!getcwd(buf, sizeof(buf))) {
        fprintf(stderr, "[ERR] pwd: %s\n", strerror(errno));
        return 1;
    }
    printf("%s\n", buf);
    return 0;
}

static int cmd_cd(size_t argc, char *const argv[]) {
    const char *target = NULL;
    int print_new = 0;

    if (argc <= 1) {
        target = getenv("HOME");
        if (!target || target[0] == '\0') {
            target = "/";
        }
    } else if (strcmp(argv[1], "-") == 0) {
        target = getenv("OLDPWD");
        if (!target || target[0] == '\0') {
            fprintf(stderr, "[ERR] cd: OLDPWD not set\n");
            return 1;
        }
        print_new = 1;
    } else {
        target = argv[1];
    }

    char oldpwd[1024];
    int has_old = (getcwd(oldpwd, sizeof(oldpwd)) != NULL);

    if (chdir(target) < 0) {
        fprintf(stderr, "[ERR] cd: %s: %s\n", target, strerror(errno));
        return 1;
    }

    if (has_old) {
        setenv("OLDPWD", oldpwd, 1);
    }
    char newpwd[1024];
    if (getcwd(newpwd, sizeof(newpwd)) != NULL) {
        setenv("PWD", newpwd, 1);
        if (print_new) {
            printf("%s\n", newpwd);
        }
    }
    return 0;
}

static int cmd_history(struct shell_state *state, size_t argc, char *const argv[]) {
    if (argc > 1 && strcmp(argv[1], "-c") == 0) {
        history_free(state);
        return 0;
    }
    for (size_t i = 0; i < state->history_count; i++) {
        printf("  %4zu  %s\n", i + 1, state->history[i]);
    }
    return 0;
}

static int cmd_exit(struct shell_state *state, size_t argc, char *const argv[]) {
    state->should_exit = 1;
    if (argc <= 1) {
        return state->last_status;
    }
    char *endptr = NULL;
    errno = 0;
    long code = strtol(argv[1], &endptr, 10);
    if (errno != 0 || endptr == argv[1] || *endptr != '\0') {
        fprintf(stderr, "[ERR] exit: numeric argument required: %s\n", argv[1]);
        return 2;
    }
    return (int)(code & 0xff);
}

static int cmd_jobs(struct shell_state *state) {
    reap_bg_jobs(state, 0);
    for (size_t i = 0; i < MAX_JOBS; i++) {
        if (state->jobs[i].running) {
            printf("[%d] Running (%d)  %s\n", state->jobs[i].id,
                   (int)state->jobs[i].last_pid,
                   state->jobs[i].cmd ? state->jobs[i].cmd : "");
        }
    }
    return 0;
}

static int cmd_fg(struct shell_state *state, size_t argc, char *const argv[]) {
    int target_id = -1;
    if (argc > 1) {
        target_id = atoi(argv[1]);
    }

    ssize_t idx = -1;
    for (size_t i = 0; i < MAX_JOBS; i++) {
        if (state->jobs[i].running) {
            if (target_id < 0 || state->jobs[i].id == target_id) {
                idx = (ssize_t)i;
                if (target_id >= 0) {
                    break;
                }
            }
        }
    }
    if (idx < 0) {
        fprintf(stderr, "[ERR] fg: no current job\n");
        return 1;
    }

    pid_t pgid = state->jobs[idx].pgid;
    pid_t pid = state->jobs[idx].last_pid;
    int interactive = isatty(STDIN_FILENO);
    pid_t shell_pgid = interactive ? getpgrp() : 0;

    if (interactive) {
        tcsetpgrp(STDIN_FILENO, pgid);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            status = -1;
            break;
        }
    }
    if (interactive) {
        tcsetpgrp(STDIN_FILENO, shell_pgid);
    }

    state->jobs[idx].running = 0;
    free(state->jobs[idx].cmd);
    state->jobs[idx].cmd = NULL;

    if (status == -1) {
        return 1;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

static const char *const builtin_names[] = {
    "help", "clear", "mem", "uptime", "ls", "cat",
    "cd", "pwd", "history", "jobs", "fg",
    "env", "export", "unset", "reboot", "poweroff", "exit",
};

#define BUILTIN_COUNT (sizeof(builtin_names) / sizeof(builtin_names[0]))

static int is_builtin_cmd(const char *name) {
    for (size_t i = 0; i < BUILTIN_COUNT; i++) {
        if (strcmp(name, builtin_names[i]) == 0) {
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
    if (strcmp(name, "cd") == 0) {
        return cmd_cd(cmd->argc, cmd->argv);
    }
    if (strcmp(name, "pwd") == 0) {
        return cmd_pwd();
    }
    if (strcmp(name, "history") == 0) {
        return cmd_history(state, cmd->argc, cmd->argv);
    }
    if (strcmp(name, "jobs") == 0) {
        return cmd_jobs(state);
    }
    if (strcmp(name, "fg") == 0) {
        return cmd_fg(state, cmd->argc, cmd->argv);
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
        return cmd_exit(state, cmd->argc, cmd->argv);
    }
    return 127;
}

static void eval_line(struct shell_state *state, const char *line) {
    struct sh_list list;
    char err[128];
    if (sh_split_list(line, &list, err, sizeof(err)) < 0) {
        printf("[ERR] Syntax error: %s\n", err[0] ? err : "invalid input");
        state->last_status = 2;
        return;
    }

    int should_run = 1;
    for (size_t i = 0; i < list.count && !state->should_exit; i++) {
        if (should_run) {
            struct sh_pipeline pl;
            struct sh_expand_ctx ctx = {
                .last_status = state->last_status,
                .expand_vars = 1,
                .getenv_fn = NULL,
                .pos_argc = state->pos_argc,
                .pos_argv = state->pos_argv,
            };
            if (sh_parse_pipeline(list.items[i].cmd_text, &pl, &ctx, err, sizeof(err)) < 0) {
                printf("[ERR] Syntax error: %s\n", err[0] ? err : "invalid input");
                state->last_status = 2;
                break;
            }
            if (pl.count > 0) {
                int bg = (list.items[i].sep == SH_SEP_BG);
                pid_t pgid = 0;
                pid_t last_pid = 0;
                state->last_status =
                    sh_exec_pipeline_ex(&pl, bg, state->job_control, &pgid, &last_pid,
                                        is_builtin_cmd, run_builtin_cmd, state);
                if (bg && last_pid > 0) {
                    add_bg_job(state, pgid, last_pid, list.items[i].cmd_text);
                }
            }
            sh_free_pipeline(&pl);
        }

        enum sh_sep sep = list.items[i].sep;
        if (sep == SH_SEP_AND) {
            should_run = (state->last_status == 0);
        } else if (sep == SH_SEP_OR) {
            should_run = (state->last_status != 0);
        } else {
            should_run = 1;
        }
    }

    sh_free_list(&list);
}

static int run_stream(struct shell_state *state, FILE *fp) {
    char *input = NULL;
    size_t input_cap = 0;
    while (!state->should_exit) {
        ssize_t nread = getline(&input, &input_cap, fp);
        if (nread < 0) {
            break;
        }
        eval_line(state, input);
    }
    free(input);
    return state->last_status;
}

int main(int argc, char **argv) {
    struct shell_state state = {0};
    state.pos_argc = argc;
    state.pos_argv = argv;

    int arg_idx = 1;
    int force_interactive = 0;
    int run_cmd_string = 0;
    const char *cmd_string = NULL;

    while (arg_idx < argc && argv[arg_idx][0] == '-' && argv[arg_idx][1] != '\0') {
        if (strcmp(argv[arg_idx], "--") == 0) {
            arg_idx++;
            break;
        }
        if (strcmp(argv[arg_idx], "-i") == 0) {
            force_interactive = 1;
            arg_idx++;
        } else if (strcmp(argv[arg_idx], "-c") == 0) {
            run_cmd_string = 1;
            arg_idx++;
            if (arg_idx >= argc) {
                fprintf(stderr, "[ERR] sh: -c requires an argument\n");
                return 2;
            }
            cmd_string = argv[arg_idx++];
            break;
        } else {
            fprintf(stderr, "[ERR] sh: unknown option '%s'\n", argv[arg_idx]);
            return 2;
        }
    }

    if (run_cmd_string) {
        if (arg_idx < argc) {
            state.pos_argc = argc - arg_idx;
            state.pos_argv = &argv[arg_idx];
        } else {
            state.pos_argc = 1;
            state.pos_argv = argv;
        }
        eval_line(&state, cmd_string);
        free_bg_jobs(&state);
        history_free(&state);
        if (state.power_sig != 0) {
            kill(1, state.power_sig);
        }
        return state.last_status;
    }

    if (arg_idx < argc) {
        const char *script_path = argv[arg_idx];
        FILE *fp = fopen(script_path, "r");
        if (!fp) {
            fprintf(stderr, "[ERR] sh: cannot open '%s': %s\n", script_path, strerror(errno));
            return 127;
        }
        state.pos_argc = argc - arg_idx;
        state.pos_argv = &argv[arg_idx];
        run_stream(&state, fp);
        fclose(fp);
        free_bg_jobs(&state);
        history_free(&state);
        if (state.power_sig != 0) {
            kill(1, state.power_sig);
        }
        return state.last_status;
    }

    int interactive = force_interactive || isatty(STDIN_FILENO);
    if (interactive) {
        setup_shell_signals();
        state.job_control = isatty(STDIN_FILENO);
        printf("\nWinLinux Shell v0.4 - Type 'help' for commands.\n");
    }

    char *input = NULL;
    size_t input_cap = 0;

    while (!state.should_exit) {
        reap_bg_jobs(&state, interactive);

        if (interactive) {
            char *line = sh_readline_fd(STDIN_FILENO, STDOUT_FILENO, "winlinux> ",
                                        state.history, state.history_count,
                                        builtin_names, BUILTIN_COUNT);
            if (!line) {
                break;
            }
            history_add(&state, line);
            eval_line(&state, line);
            free(line);
        } else {
            ssize_t nread = getline(&input, &input_cap, stdin);
            if (nread < 0) {
                break;
            }
            history_add(&state, input);
            eval_line(&state, input);
        }
    }

    free_bg_jobs(&state);
    history_free(&state);
    free(input);
    if (state.power_sig != 0) {
        kill(1, state.power_sig);
    }
    return state.last_status;
}
