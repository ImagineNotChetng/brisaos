#ifndef WINLINUX_SHELL_PARSER_H
#define WINLINUX_SHELL_PARSER_H

#include <stddef.h>

struct sh_tokens {
    char **items;
    size_t count;
};

/*
 * Tokenizes a shell command line into dynamically allocated argument strings.
 * Handles single quotes, double quotes, backslash escapes, and '#' comments.
 * Returns 0 on success (caller must free with sh_free_tokens), or -1 on error
 * (syntax error such as unclosed quotes, or allocation failure).
 */
int sh_tokenize(const char *line, struct sh_tokens *out, char *errbuf, size_t errbuf_sz);

/* Frees all strings and the items array inside a sh_tokens structure. */
void sh_free_tokens(struct sh_tokens *tokens);

#endif
