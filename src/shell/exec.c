#define _POSIX_C_SOURCE 200809L

#include "exec.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

/* Checks whether path points to a non-directory executable file. */
static int check_executable(const char *path, int explicit_path, int *saw_eacces) {
    struct stat st;
    if (stat(path, &st) < 0) {
        if (explicit_path && (errno == EACCES || errno == ENOTDIR)) {
            *saw_eacces = 1;
        }
        return -1;
    }
    if (S_ISDIR(st.st_mode)) {
        *saw_eacces = 1;
        return -1;
    }
    if (access(path, X_OK) < 0) {
        if (errno == EACCES) {
            *saw_eacces = 1;
        }
        return -1;
    }
    return 0;
}

int sh_resolve_path(const char *cmd, const char *path_env, char *out, size_t out_sz,
                    int *exit_code) {
    if (!cmd || cmd[0] == '\0' || !out || out_sz == 0) {
        if (exit_code) {
            *exit_code = 127;
        }
        return -1;
    }

    int saw_eacces = 0;

    if (strchr(cmd, '/') != NULL) {
        if (check_executable(cmd, 1, &saw_eacces) == 0) {
            int n = snprintf(out, out_sz, "%s", cmd);
            if (n > 0 && (size_t)n < out_sz) {
                return 0;
            }
        }
        if (exit_code) {
            *exit_code = saw_eacces ? 126 : 127;
        }
        return -1;
    }

    if (!path_env || path_env[0] == '\0') {
        if (exit_code) {
            *exit_code = 127;
        }
        return -1;
    }

    const char *p = path_env;
    while (1) {
        const char *colon = strchr(p, ':');
        size_t dir_len = colon ? (size_t)(colon - p) : strlen(p);

        char cand[512];
        int n;
        if (dir_len == 0) {
            n = snprintf(cand, sizeof(cand), "./%s", cmd);
        } else {
            n = snprintf(cand, sizeof(cand), "%.*s/%s", (int)dir_len, p, cmd);
        }

        if (n > 0 && (size_t)n < sizeof(cand) && check_executable(cand, 0, &saw_eacces) == 0) {
            int out_n = snprintf(out, out_sz, "%s", cand);
            if (out_n > 0 && (size_t)out_n < out_sz) {
                return 0;
            }
        }

        if (!colon) {
            break;
        }
        p = colon + 1;
    }

    if (exit_code) {
        *exit_code = saw_eacces ? 126 : 127;
    }
    return -1;
}

static int wait_status_to_code(int status) {
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

static int apply_redir_fd(const char *path, int flags, int target_fd) {
    int fd = open(path, flags, 0644);
    if (fd < 0) {
        fprintf(stderr, "[ERR] Cannot open '%s': %s\n", path, strerror(errno));
        return -1;
    }
    if (fd != target_fd) {
        dup2(fd, target_fd);
        close(fd);
    }
    return 0;
}

static int apply_redirections(const struct sh_cmd *cmd) {
    if (cmd->redir_in) {
        if (apply_redir_fd(cmd->redir_in, O_RDONLY, STDIN_FILENO) < 0) {
            return -1;
        }
    }
    if (cmd->redir_out) {
        int flags = O_WRONLY | O_CREAT | (cmd->redir_out_append ? O_APPEND : O_TRUNC);
        if (apply_redir_fd(cmd->redir_out, flags, STDOUT_FILENO) < 0) {
            return -1;
        }
    }
    if (cmd->redir_err) {
        int flags = O_WRONLY | O_CREAT | (cmd->redir_err_append ? O_APPEND : O_TRUNC);
        if (apply_redir_fd(cmd->redir_err, flags, STDERR_FILENO) < 0) {
            return -1;
        }
    }
    return 0;
}

static int run_single_builtin(const struct sh_cmd *cmd, sh_builtin_run_fn run_builtin,
                              void *userdata) {
    int saved_in = -1;
    int saved_out = -1;
    int saved_err = -1;

    if (cmd->redir_in) {
        saved_in = dup(STDIN_FILENO);
        if (saved_in < 0) {
            return 1;
        }
    }
    if (cmd->redir_out) {
        saved_out = dup(STDOUT_FILENO);
        if (saved_out < 0) {
            if (saved_in >= 0) {
                close(saved_in);
            }
            return 1;
        }
    }
    if (cmd->redir_err) {
        saved_err = dup(STDERR_FILENO);
        if (saved_err < 0) {
            if (saved_in >= 0) {
                close(saved_in);
            }
            if (saved_out >= 0) {
                close(saved_out);
            }
            return 1;
        }
    }

    int rc = 1;
    if (apply_redirections(cmd) == 0) {
        rc = run_builtin(cmd, userdata);
        fflush(stdout);
        fflush(stderr);
    }

    if (saved_in >= 0) {
        dup2(saved_in, STDIN_FILENO);
        close(saved_in);
    }
    if (saved_out >= 0) {
        dup2(saved_out, STDOUT_FILENO);
        close(saved_out);
    }
    if (saved_err >= 0) {
        dup2(saved_err, STDERR_FILENO);
        close(saved_err);
    }
    return rc;
}

static void reset_job_signals(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = SIG_DFL;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGQUIT, &sa, NULL);
    sigaction(SIGTSTP, &sa, NULL);
    sigaction(SIGTTIN, &sa, NULL);
    sigaction(SIGTTOU, &sa, NULL);
}

_Noreturn static void exec_pipeline_child(const struct sh_cmd *cmd, pid_t pgid, int in_fd,
                                          int out_fd, int close_fd,
                                          sh_builtin_check_fn is_builtin,
                                          sh_builtin_run_fn run_builtin, void *userdata) {
    reset_job_signals();
    setpgid(0, pgid);

    if (close_fd >= 0) {
        close(close_fd);
    }
    if (in_fd >= 0 && in_fd != STDIN_FILENO) {
        dup2(in_fd, STDIN_FILENO);
        close(in_fd);
    }
    if (out_fd >= 0 && out_fd != STDOUT_FILENO) {
        dup2(out_fd, STDOUT_FILENO);
        close(out_fd);
    }

    if (apply_redirections(cmd) < 0) {
        _exit(1);
    }

    if (is_builtin && run_builtin && cmd->argc > 0 && is_builtin(cmd->argv[0])) {
        int rc = run_builtin(cmd, userdata);
        fflush(stdout);
        fflush(stderr);
        _exit(rc);
    }

    char resolved[512];
    int err_code = 127;
    if (sh_resolve_path(cmd->argv[0], getenv("PATH"), resolved, sizeof(resolved), &err_code) < 0) {
        if (err_code == 126) {
            fprintf(stderr, "[ERR] Permission denied: %s\n", cmd->argv[0]);
        } else {
            fprintf(stderr, "[ERR] Command not found: %s\n", cmd->argv[0]);
        }
        _exit(err_code);
    }

    execve(resolved, cmd->argv, environ);
    fprintf(stderr, "[ERR] execve(%s) failed: %s\n", resolved, strerror(errno));
    _exit((errno == EACCES || errno == EISDIR || errno == ENOEXEC) ? 126 : 127);
}

int sh_exec_external(char *const argv[]) {
    if (!argv || !argv[0]) {
        return 127;
    }
    struct sh_cmd cmd = {0};
    cmd.argv = (char **)argv;
    while (argv[cmd.argc] != NULL) {
        cmd.argc++;
    }
    struct sh_pipeline pl = { .cmds = &cmd, .count = 1 };
    return sh_exec_pipeline(&pl, NULL, NULL, NULL);
}

int sh_exec_pipeline(const struct sh_pipeline *pl, sh_builtin_check_fn is_builtin,
                     sh_builtin_run_fn run_builtin, void *userdata) {
    return sh_exec_pipeline_ex(pl, 0, 0, NULL, NULL, is_builtin, run_builtin, userdata);
}

int sh_exec_pipeline_ex(const struct sh_pipeline *pl, int background, int job_control,
                        pid_t *out_pgid, pid_t *out_last_pid,
                        sh_builtin_check_fn is_builtin, sh_builtin_run_fn run_builtin,
                        void *userdata) {
    if (!pl || pl->count == 0) {
        return 0;
    }

    if (!background && pl->count == 1 && is_builtin && run_builtin && pl->cmds[0].argc > 0 &&
        is_builtin(pl->cmds[0].argv[0])) {
        return run_single_builtin(&pl->cmds[0], run_builtin, userdata);
    }

    pid_t *pids = calloc(pl->count, sizeof(pid_t));
    if (!pids) {
        return 1;
    }

    int interactive = job_control && isatty(STDIN_FILENO);
    pid_t shell_pgid = interactive ? getpgrp() : 0;
    pid_t pgid = 0;
    int prev_read = -1;
    size_t spawned = 0;
    int setup_err = 0;

    for (size_t i = 0; i < pl->count; i++) {
        const struct sh_cmd *cmd = &pl->cmds[i];
        int pipefd[2] = {-1, -1};
        int has_next = (i + 1 < pl->count);

        if (has_next) {
            if (pipe(pipefd) < 0) {
                fprintf(stderr, "[ERR] pipe() failed: %s\n", strerror(errno));
                setup_err = 1;
                break;
            }
        }

        fflush(stdout);
        fflush(stderr);

        pid_t pid = fork();
        if (pid < 0) {
            fprintf(stderr, "[ERR] fork() failed: %s\n", strerror(errno));
            if (has_next) {
                close(pipefd[0]);
                close(pipefd[1]);
            }
            setup_err = 1;
            break;
        }

        if (pid == 0) {
            exec_pipeline_child(cmd, pgid, prev_read, pipefd[1], pipefd[0],
                                is_builtin, run_builtin, userdata);
        }

        if (pgid == 0) {
            pgid = pid;
        }
        setpgid(pid, pgid);
        if (!background && interactive && i == 0) {
            tcsetpgrp(STDIN_FILENO, pgid);
        }

        pids[spawned++] = pid;
        if (prev_read >= 0) {
            close(prev_read);
        }
        if (has_next) {
            close(pipefd[1]);
            prev_read = pipefd[0];
        } else {
            prev_read = -1;
        }
    }

    if (prev_read >= 0) {
        close(prev_read);
    }

    if (background && !setup_err && spawned > 0) {
        if (out_pgid) {
            *out_pgid = pgid;
        }
        if (out_last_pid) {
            *out_last_pid = pids[spawned - 1];
        }
        free(pids);
        return 0;
    }

    int last_rc = setup_err ? 1 : 0;
    int killed_by_sigint = 0;
    for (size_t i = 0; i < spawned; i++) {
        int status = 0;
        while (waitpid(pids[i], &status, 0) < 0) {
            if (errno != EINTR) {
                status = -1;
                break;
            }
        }
        if (!setup_err && i == spawned - 1) {
            last_rc = (status == -1) ? 1 : wait_status_to_code(status);
            if (status != -1 && WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) {
                killed_by_sigint = 1;
            }
        }
    }

    if (interactive) {
        tcsetpgrp(STDIN_FILENO, shell_pgid);
    }
    if (killed_by_sigint) {
        putchar('\n');
        fflush(stdout);
    }

    free(pids);
    return last_rc;
}
