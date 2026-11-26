#ifndef WINLINUX_SHELL_PARSER_H
#define WINLINUX_SHELL_PARSER_H

#include <stddef.h>

struct sh_tokens {
    char **items;
    size_t count;
};

struct sh_expand_ctx {
    int last_status;
    int expand_vars;
    const char *(*getenv_fn)(const char *name);
    int pos_argc;
    char *const *pos_argv;
};

struct sh_cmd {
    char **argv;
    size_t argc;
    char *redir_in;
    char *redir_out;
    int redir_out_append;
    char *redir_err;
    int redir_err_append;
};

struct sh_pipeline {
    struct sh_cmd *cmds;
    size_t count;
};

enum sh_sep {
    SH_SEP_END = 0,
    SH_SEP_SEMI,
    SH_SEP_AND,
    SH_SEP_OR,
    SH_SEP_BG
};

struct sh_list_item {
    char *cmd_text;
    enum sh_sep sep;
};

struct sh_list {
    struct sh_list_item *items;
    size_t count;
};

/*
 * Splits a shell command line on unquoted ';', '&', '&&', and '||' operators,
 * respecting quotes, backslash escapes, and '#' comments.
 * Returns 0 on success (caller frees with sh_free_list), or -1 on syntax error.
 */
int sh_split_list(const char *line, struct sh_list *out, char *errbuf, size_t errbuf_sz);

/* Frees all memory owned by a sh_list structure. */
void sh_free_list(struct sh_list *list);

/*
 * Tokenizes a shell command line into dynamically allocated argument strings.
 * Handles single quotes, double quotes, backslash escapes, and '#' comments.
 * When ctx is non-NULL, expands $? (and variables when expand_vars is set)
 * outside single quotes.
 * Returns 0 on success (caller must free with sh_free_tokens), or -1 on error.
 */
int sh_tokenize_with_ctx(const char *line, struct sh_tokens *out,
                         const struct sh_expand_ctx *ctx, char *errbuf, size_t errbuf_sz);

/* Convenience wrapper for sh_tokenize_with_ctx with ctx == NULL. */
int sh_tokenize(const char *line, struct sh_tokens *out, char *errbuf, size_t errbuf_sz);

/* Frees all strings and the items array inside a sh_tokens structure. */
void sh_free_tokens(struct sh_tokens *tokens);

/*
 * Parses a shell command line into a pipeline of commands separated by '|',
 * supporting '<', '>', '>>', '2>', and '2>>' redirections (outside quotes).
 * Returns 0 on success (out->count == 0 for empty/comment lines), or -1 on error.
 */
int sh_parse_pipeline(const char *line, struct sh_pipeline *out,
                      const struct sh_expand_ctx *ctx, char *errbuf, size_t errbuf_sz);

/* Frees all memory owned by a sh_pipeline structure. */
void sh_free_pipeline(struct sh_pipeline *pl);

#endif
