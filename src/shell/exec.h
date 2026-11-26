#ifndef WINLINUX_SHELL_EXEC_H
#define WINLINUX_SHELL_EXEC_H

#include "parser.h"

#include <stddef.h>
#include <sys/types.h>

typedef int (*sh_builtin_check_fn)(const char *name);
typedef int (*sh_builtin_run_fn)(const struct sh_cmd *cmd, void *userdata);

/*
 * Resolves a command name to an executable path using PATH if it contains no '/'.
 * Returns 0 and writes the resolved path to out on success.
 * Returns -1 on failure and sets *exit_code to 127 (not found) or 126 (not executable).
 */
int sh_resolve_path(const char *cmd, const char *path_env, char *out, size_t out_sz,
                    int *exit_code);

/*
 * Forks and executes argv[0] via execve with PATH lookup and waits for completion.
 * Returns the child's shell exit status (0..255, or 128+sig, 126, 127).
 */
int sh_exec_external(char *const argv[]);

/*
 * Executes a parsed pipeline (1 or more commands connected by '|') with I/O
 * redirections (<, >, >>, 2>, 2>>). Single built-ins execute in-process so
 * state changes (export, unset, cd, exit) persist; piped built-ins run in a
 * forked child. Returns the exit status of the last command in the pipeline.
 */
int sh_exec_pipeline(const struct sh_pipeline *pl, sh_builtin_check_fn is_builtin,
                     sh_builtin_run_fn run_builtin, void *userdata);

/*
 * Extended pipeline execution supporting foreground/background job control.
 * When background != 0, places children in a new process group, returns
 * immediately without waiting, and writes pgid and last_pid if non-NULL.
 * When job_control != 0, manages foreground TTY process group via tcsetpgrp().
 */
int sh_exec_pipeline_ex(const struct sh_pipeline *pl, int background, int job_control,
                        pid_t *out_pgid, pid_t *out_last_pid,
                        sh_builtin_check_fn is_builtin, sh_builtin_run_fn run_builtin,
                        void *userdata);

#endif
