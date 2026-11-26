#ifndef WINLINUX_SHELL_LINEEDIT_H
#define WINLINUX_SHELL_LINEEDIT_H

#include <stddef.h>

struct sh_completions {
    char **items;
    size_t count;
    size_t lcp_len;
};

/*
 * Computes sorted, deduplicated Tab completion candidates for the word ending at
 * cursor inside line. Completes commands (builtins + PATH executables) when in
 * command position without '/', or filesystem paths otherwise.
 * Directory matches end with '/'.
 * Returns 0 on success (caller frees with sh_free_completions), or -1 on OOM.
 */
int sh_complete_word(const char *line, size_t cursor, const char *const *builtins,
                     size_t builtin_count, size_t *word_start_out,
                     struct sh_completions *out);

/* Frees all strings and array inside a sh_completions structure. */
void sh_free_completions(struct sh_completions *comp);

/*
 * Reads one edited line from in_fd (writing prompt and visual updates to out_fd).
 * Supports Left/Right/Home/End, Backspace/Delete, Up/Down history navigation,
 * Ctrl+A/E/U/K/L/C/D, and Tab completion for commands and paths.
 * Returns a heap-allocated NUL-terminated string (without trailing newline),
 * or NULL on EOF (Ctrl+D on an empty line or closed stream).
 */
char *sh_readline_fd(int in_fd, int out_fd, const char *prompt, char *const *history,
                     size_t history_count, const char *const *builtins, size_t builtin_count);

#endif
