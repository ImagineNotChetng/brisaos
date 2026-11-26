#include "parser.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct strbuf {
    char *data;
    size_t len;
    size_t cap;
};

/* Appends one byte to a dynamically growing string buffer. */
static int strbuf_push(struct strbuf *sb, char c) {
    if (sb->len + 1 >= sb->cap) {
        size_t new_cap = sb->cap == 0 ? 32 : sb->cap * 2;
        char *tmp = realloc(sb->data, new_cap);
        if (!tmp) {
            return -1;
        }
        sb->data = tmp;
        sb->cap = new_cap;
    }
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
    return 0;
}

/* Finalizes the string buffer into a heap-allocated NUL-terminated string. */
static char *strbuf_take(struct strbuf *sb) {
    if (!sb->data) {
        char *empty = malloc(1);
        if (empty) {
            empty[0] = '\0';
        }
        return empty;
    }
    char *res = sb->data;
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    return res;
}

/* Frees any owned buffer inside a strbuf. */
static void strbuf_free(struct strbuf *sb) {
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

/* Appends a finalized token string to the sh_tokens array, keeping NULL terminator. */
static int tokens_push(struct sh_tokens *out, size_t *cap, char *word) {
    if (!word) {
        return -1;
    }
    if (out->count + 2 > *cap) {
        size_t new_cap = *cap == 0 ? 8 : (*cap) * 2;
        char **tmp = realloc(out->items, new_cap * sizeof(char *));
        if (!tmp) {
            free(word);
            return -1;
        }
        out->items = tmp;
        *cap = new_cap;
    }
    out->items[out->count++] = word;
    out->items[out->count] = NULL;
    return 0;
}

static void set_err(char *errbuf, size_t errbuf_sz, const char *msg) {
    if (errbuf && errbuf_sz > 0) {
        snprintf(errbuf, errbuf_sz, "%s", msg);
    }
}

static int is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Appends a NUL-terminated string to a strbuf. */
static int strbuf_push_str(struct strbuf *sb, const char *s) {
    while (*s != '\0') {
        if (strbuf_push(sb, *s) < 0) {
            return -1;
        }
        s++;
    }
    return 0;
}

static int is_var_start(char c) {
    return isalpha((unsigned char)c) || c == '_';
}

static int is_var_char(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

static const char *lookup_var(const struct sh_expand_ctx *ctx, const char *name) {
    if (ctx && ctx->getenv_fn) {
        return ctx->getenv_fn(name);
    }
    return getenv(name);
}

/*
 * Expands a '$' sequence starting at *p (pointing at '$') when ctx is set.
 * Advances *p past the consumed characters and appends to sb.
 * Returns 0 on success, -1 on OOM, -2 on syntax error.
 */
static int expand_dollar(const char **p, struct strbuf *sb, const struct sh_expand_ctx *ctx) {
    char next = (*p)[1];
    if (next == '?') {
        char num[32];
        snprintf(num, sizeof(num), "%d", ctx->last_status);
        *p += 2;
        return strbuf_push_str(sb, num);
    }
    if (next == '$') {
        char num[32];
        snprintf(num, sizeof(num), "%d", (int)getpid());
        *p += 2;
        return strbuf_push_str(sb, num);
    }
    if (ctx->expand_vars && next == '{') {
        const char *start = *p + 2;
        const char *end = strchr(start, '}');
        if (!end || end == start || !is_var_start(*start)) {
            return -2;
        }
        for (const char *q = start + 1; q < end; q++) {
            if (!is_var_char(*q)) {
                return -2;
            }
        }
        size_t len = (size_t)(end - start);
        char *name = malloc(len + 1);
        if (!name) {
            return -1;
        }
        memcpy(name, start, len);
        name[len] = '\0';
        const char *val = lookup_var(ctx, name);
        free(name);
        *p = end + 1;
        return val ? strbuf_push_str(sb, val) : 0;
    }
    if (ctx->expand_vars && is_var_start(next)) {
        const char *start = *p + 1;
        const char *end = start + 1;
        while (is_var_char(*end)) {
            end++;
        }
        size_t len = (size_t)(end - start);
        char *name = malloc(len + 1);
        if (!name) {
            return -1;
        }
        memcpy(name, start, len);
        name[len] = '\0';
        const char *val = lookup_var(ctx, name);
        free(name);
        *p = end;
        return val ? strbuf_push_str(sb, val) : 0;
    }
    (*p)++;
    return strbuf_push(sb, '$');
}

int sh_tokenize_with_ctx(const char *line, struct sh_tokens *out,
                         const struct sh_expand_ctx *ctx, char *errbuf, size_t errbuf_sz) {
    if (!line || !out) {
        set_err(errbuf, errbuf_sz, "invalid argument");
        return -1;
    }

    out->items = NULL;
    out->count = 0;
    if (errbuf && errbuf_sz > 0) {
        errbuf[0] = '\0';
    }

    size_t cap = 0;
    struct strbuf cur = {0};
    int in_token = 0;
    const char *p = line;

    while (*p != '\0') {
        char c = *p;

        if (!in_token && is_ws(c)) {
            p++;
            continue;
        }

        if (!in_token && c == '#') {
            break;
        }

        if (is_ws(c)) {
            if (tokens_push(out, &cap, strbuf_take(&cur)) < 0) {
                set_err(errbuf, errbuf_sz, "out of memory");
                goto fail;
            }
            in_token = 0;
            p++;
            continue;
        }

        if (c == '\'') {
            in_token = 1;
            p++;
            while (*p != '\0' && *p != '\'') {
                if (strbuf_push(&cur, *p) < 0) {
                    set_err(errbuf, errbuf_sz, "out of memory");
                    goto fail;
                }
                p++;
            }
            if (*p != '\'') {
                set_err(errbuf, errbuf_sz, "unclosed single quote");
                goto fail;
            }
            p++;
            continue;
        }

        if (c == '"') {
            in_token = 1;
            p++;
            while (*p != '\0' && *p != '"') {
                if (*p == '\\') {
                    char next = p[1];
                    if (next == '\0') {
                        set_err(errbuf, errbuf_sz, "unclosed double quote");
                        goto fail;
                    }
                    if (next == '"' || next == '\\' || next == '$' || next == '`') {
                        if (strbuf_push(&cur, next) < 0) {
                            set_err(errbuf, errbuf_sz, "out of memory");
                            goto fail;
                        }
                        p += 2;
                        continue;
                    }
                    if (next == '\n') {
                        p += 2;
                        continue;
                    }
                }
                if (*p == '$' && ctx) {
                    int rc = expand_dollar(&p, &cur, ctx);
                    if (rc < 0) {
                        set_err(errbuf, errbuf_sz,
                                rc == -2 ? "invalid variable expansion" : "out of memory");
                        goto fail;
                    }
                    continue;
                }
                if (strbuf_push(&cur, *p) < 0) {
                    set_err(errbuf, errbuf_sz, "out of memory");
                    goto fail;
                }
                p++;
            }
            if (*p != '"') {
                set_err(errbuf, errbuf_sz, "unclosed double quote");
                goto fail;
            }
            p++;
            continue;
        }

        if (c == '\\') {
            char next = p[1];
            if (next == '\0') {
                set_err(errbuf, errbuf_sz, "trailing backslash");
                goto fail;
            }
            if (next == '\n') {
                p += 2;
                continue;
            }
            in_token = 1;
            if (strbuf_push(&cur, next) < 0) {
                set_err(errbuf, errbuf_sz, "out of memory");
                goto fail;
            }
            p += 2;
            continue;
        }

        if (c == '$' && ctx) {
            in_token = 1;
            int rc = expand_dollar(&p, &cur, ctx);
            if (rc < 0) {
                set_err(errbuf, errbuf_sz,
                        rc == -2 ? "invalid variable expansion" : "out of memory");
                goto fail;
            }
            continue;
        }

        in_token = 1;
        if (strbuf_push(&cur, c) < 0) {
            set_err(errbuf, errbuf_sz, "out of memory");
            goto fail;
        }
        p++;
    }

    if (in_token) {
        if (tokens_push(out, &cap, strbuf_take(&cur)) < 0) {
            set_err(errbuf, errbuf_sz, "out of memory");
            goto fail;
        }
    }

    strbuf_free(&cur);
    return 0;

fail:
    strbuf_free(&cur);
    sh_free_tokens(out);
    return -1;
}

int sh_tokenize(const char *line, struct sh_tokens *out, char *errbuf, size_t errbuf_sz) {
    return sh_tokenize_with_ctx(line, out, NULL, errbuf, errbuf_sz);
}

void sh_free_tokens(struct sh_tokens *tokens) {
    if (!tokens) {
        return;
    }
    if (tokens->items) {
        for (size_t i = 0; i < tokens->count; i++) {
            free(tokens->items[i]);
        }
        free(tokens->items);
    }
    tokens->items = NULL;
    tokens->count = 0;
}
