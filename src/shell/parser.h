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
};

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

#endif
