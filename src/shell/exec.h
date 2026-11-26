#ifndef WINLINUX_SHELL_EXEC_H
#define WINLINUX_SHELL_EXEC_H

#include <stddef.h>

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

#endif
