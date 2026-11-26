#include "exec.h"

#include <errno.h>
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

int sh_exec_external(char *const argv[]) {
    if (!argv || !argv[0]) {
        return 127;
    }

    char resolved[512];
    int err_code = 127;
    if (sh_resolve_path(argv[0], getenv("PATH"), resolved, sizeof(resolved), &err_code) < 0) {
        if (err_code == 126) {
            fprintf(stderr, "[ERR] Permission denied: %s\n", argv[0]);
        } else {
            fprintf(stderr, "[ERR] Command not found: %s\n", argv[0]);
        }
        return err_code;
    }

    fflush(stdout);
    fflush(stderr);

    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "[ERR] fork() failed: %s\n", strerror(errno));
        return 1;
    }

    if (pid == 0) {
        execve(resolved, argv, environ);
        fprintf(stderr, "[ERR] execve(%s) failed: %s\n", resolved, strerror(errno));
        _exit((errno == EACCES || errno == EISDIR || errno == ENOEXEC) ? 126 : 127);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno == EINTR) {
            continue;
        }
        fprintf(stderr, "[ERR] waitpid() failed: %s\n", strerror(errno));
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
