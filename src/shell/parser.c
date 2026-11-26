#include "parser.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum lex_kind {
    LEX_WORD = 0,
    LEX_PIPE,
    LEX_REDIR_IN,
    LEX_REDIR_OUT,
    LEX_REDIR_APP,
    LEX_REDIR_ERR,
    LEX_REDIR_ERR_APP
};

struct lex_token {
    enum lex_kind kind;
    char *text;
};

struct lex_list {
    struct lex_token *items;
    size_t count;
    size_t cap;
};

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

static void lex_list_free(struct lex_list *list) {
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->items[i].text);
        }
        free(list->items);
    }
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}

static int lex_list_push(struct lex_list *list, enum lex_kind kind, char *text) {
    if (kind == LEX_WORD && !text) {
        return -1;
    }
    if (list->count >= list->cap) {
        size_t new_cap = list->cap == 0 ? 8 : list->cap * 2;
        struct lex_token *tmp = realloc(list->items, new_cap * sizeof(*tmp));
        if (!tmp) {
            free(text);
            return -1;
        }
        list->items = tmp;
        list->cap = new_cap;
    }
    list->items[list->count].kind = kind;
    list->items[list->count].text = text;
    list->count++;
    return 0;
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
    if (ctx->expand_vars && next == '#') {
        char num[32];
        int n_args = ctx->pos_argc > 0 ? (ctx->pos_argc - 1) : 0;
        snprintf(num, sizeof(num), "%d", n_args);
        *p += 2;
        return strbuf_push_str(sb, num);
    }
    if (ctx->expand_vars && next >= '0' && next <= '9') {
        int idx = next - '0';
        *p += 2;
        if (ctx->pos_argv && idx < ctx->pos_argc && ctx->pos_argv[idx]) {
            return strbuf_push_str(sb, ctx->pos_argv[idx]);
        }
        return 0;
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

/* Lexes line into words and (when recognize_ops != 0) unquoted pipeline/redir operators. */
static int lex_line(const char *line, int recognize_ops, const struct sh_expand_ctx *ctx,
                    struct lex_list *out, char *errbuf, size_t errbuf_sz) {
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
            if (lex_list_push(out, LEX_WORD, strbuf_take(&cur)) < 0) {
                set_err(errbuf, errbuf_sz, "out of memory");
                goto fail;
            }
            in_token = 0;
            p++;
            continue;
        }

        if (recognize_ops) {
            if (!in_token && c == '2' && p[1] == '>') {
                enum lex_kind kind = (p[2] == '>') ? LEX_REDIR_ERR_APP : LEX_REDIR_ERR;
                if (lex_list_push(out, kind, NULL) < 0) {
                    set_err(errbuf, errbuf_sz, "out of memory");
                    goto fail;
                }
                p += (kind == LEX_REDIR_ERR_APP) ? 3 : 2;
                continue;
            }
            if (c == '|' || c == '<' || c == '>') {
                if (in_token) {
                    if (lex_list_push(out, LEX_WORD, strbuf_take(&cur)) < 0) {
                        set_err(errbuf, errbuf_sz, "out of memory");
                        goto fail;
                    }
                    in_token = 0;
                }
                enum lex_kind kind = LEX_PIPE;
                size_t adv = 1;
                if (c == '<') {
                    kind = LEX_REDIR_IN;
                } else if (c == '>') {
                    if (p[1] == '>') {
                        kind = LEX_REDIR_APP;
                        adv = 2;
                    } else {
                        kind = LEX_REDIR_OUT;
                    }
                }
                if (lex_list_push(out, kind, NULL) < 0) {
                    set_err(errbuf, errbuf_sz, "out of memory");
                    goto fail;
                }
                p += adv;
                continue;
            }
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
        if (lex_list_push(out, LEX_WORD, strbuf_take(&cur)) < 0) {
            set_err(errbuf, errbuf_sz, "out of memory");
            goto fail;
        }
    }

    strbuf_free(&cur);
    return 0;

fail:
    strbuf_free(&cur);
    lex_list_free(out);
    return -1;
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

    struct lex_list lex = {0};
    if (lex_line(line, 0, ctx, &lex, errbuf, errbuf_sz) < 0) {
        return -1;
    }

    size_t cap = 0;
    for (size_t i = 0; i < lex.count; i++) {
        char *text = lex.items[i].text;
        lex.items[i].text = NULL;
        if (tokens_push(out, &cap, text) < 0) {
            set_err(errbuf, errbuf_sz, "out of memory");
            lex_list_free(&lex);
            sh_free_tokens(out);
            return -1;
        }
    }

    lex_list_free(&lex);
    return 0;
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

static int cmd_push_arg(struct sh_cmd *cmd, size_t *cap, char *arg) {
    if (cmd->argc + 2 > *cap) {
        size_t new_cap = *cap == 0 ? 8 : (*cap) * 2;
        char **tmp = realloc(cmd->argv, new_cap * sizeof(char *));
        if (!tmp) {
            free(arg);
            return -1;
        }
        cmd->argv = tmp;
        *cap = new_cap;
    }
    cmd->argv[cmd->argc++] = arg;
    cmd->argv[cmd->argc] = NULL;
    return 0;
}

static int pipeline_push_cmd(struct sh_pipeline *pl, size_t *cap, const struct sh_cmd *cmd) {
    if (pl->count >= *cap) {
        size_t new_cap = *cap == 0 ? 4 : (*cap) * 2;
        struct sh_cmd *tmp = realloc(pl->cmds, new_cap * sizeof(*tmp));
        if (!tmp) {
            return -1;
        }
        pl->cmds = tmp;
        *cap = new_cap;
    }
    pl->cmds[pl->count++] = *cmd;
    return 0;
}

static void free_cmd(struct sh_cmd *cmd) {
    if (cmd->argv) {
        for (size_t i = 0; i < cmd->argc; i++) {
            free(cmd->argv[i]);
        }
        free(cmd->argv);
    }
    free(cmd->redir_in);
    free(cmd->redir_out);
    free(cmd->redir_err);
    memset(cmd, 0, sizeof(*cmd));
}

int sh_parse_pipeline(const char *line, struct sh_pipeline *out,
                      const struct sh_expand_ctx *ctx, char *errbuf, size_t errbuf_sz) {
    if (!line || !out) {
        set_err(errbuf, errbuf_sz, "invalid argument");
        return -1;
    }

    out->cmds = NULL;
    out->count = 0;
    if (errbuf && errbuf_sz > 0) {
        errbuf[0] = '\0';
    }

    struct lex_list lex = {0};
    if (lex_line(line, 1, ctx, &lex, errbuf, errbuf_sz) < 0) {
        return -1;
    }

    if (lex.count == 0) {
        lex_list_free(&lex);
        return 0;
    }

    size_t pl_cap = 0;
    struct sh_cmd cur = {0};
    size_t arg_cap = 0;

    for (size_t i = 0; i < lex.count; i++) {
        enum lex_kind k = lex.items[i].kind;
        if (k == LEX_WORD) {
            char *word = lex.items[i].text;
            lex.items[i].text = NULL;
            if (cmd_push_arg(&cur, &arg_cap, word) < 0) {
                set_err(errbuf, errbuf_sz, "out of memory");
                goto fail;
            }
        } else if (k == LEX_PIPE) {
            if (cur.argc == 0 || i + 1 >= lex.count) {
                set_err(errbuf, errbuf_sz, "unexpected '|'");
                goto fail;
            }
            if (pipeline_push_cmd(out, &pl_cap, &cur) < 0) {
                set_err(errbuf, errbuf_sz, "out of memory");
                goto fail;
            }
            memset(&cur, 0, sizeof(cur));
            arg_cap = 0;
        } else {
            if (i + 1 >= lex.count || lex.items[i + 1].kind != LEX_WORD) {
                set_err(errbuf, errbuf_sz, "missing filename after redirection");
                goto fail;
            }
            char *target = lex.items[++i].text;
            lex.items[i].text = NULL;
            if (k == LEX_REDIR_IN) {
                free(cur.redir_in);
                cur.redir_in = target;
            } else if (k == LEX_REDIR_OUT || k == LEX_REDIR_APP) {
                free(cur.redir_out);
                cur.redir_out = target;
                cur.redir_out_append = (k == LEX_REDIR_APP);
            } else {
                free(cur.redir_err);
                cur.redir_err = target;
                cur.redir_err_append = (k == LEX_REDIR_ERR_APP);
            }
        }
    }

    if (cur.argc == 0) {
        set_err(errbuf, errbuf_sz, "empty command in pipeline");
        goto fail;
    }
    if (pipeline_push_cmd(out, &pl_cap, &cur) < 0) {
        set_err(errbuf, errbuf_sz, "out of memory");
        goto fail;
    }

    lex_list_free(&lex);
    return 0;

fail:
    free_cmd(&cur);
    lex_list_free(&lex);
    sh_free_pipeline(out);
    return -1;
}

void sh_free_pipeline(struct sh_pipeline *pl) {
    if (!pl) {
        return;
    }
    if (pl->cmds) {
        for (size_t i = 0; i < pl->count; i++) {
            free_cmd(&pl->cmds[i]);
        }
        free(pl->cmds);
    }
    pl->cmds = NULL;
    pl->count = 0;
}

static int list_push_item(struct sh_list *out, size_t *cap, const char *start, size_t len,
                          enum sh_sep sep) {
    char *copy = malloc(len + 1);
    if (!copy) {
        return -1;
    }
    memcpy(copy, start, len);
    copy[len] = '\0';

    if (out->count >= *cap) {
        size_t new_cap = *cap == 0 ? 4 : (*cap) * 2;
        struct sh_list_item *tmp = realloc(out->items, new_cap * sizeof(*tmp));
        if (!tmp) {
            free(copy);
            return -1;
        }
        out->items = tmp;
        *cap = new_cap;
    }
    out->items[out->count].cmd_text = copy;
    out->items[out->count].sep = sep;
    out->count++;
    return 0;
}

static int has_non_ws(const char *start, const char *end) {
    for (const char *q = start; q < end; q++) {
        if (!is_ws(*q)) {
            return 1;
        }
    }
    return 0;
}

int sh_split_list(const char *line, struct sh_list *out, char *errbuf, size_t errbuf_sz) {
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
    const char *seg_start = line;
    const char *p = line;
    int in_squote = 0;
    int in_dquote = 0;
    int seg_has_word = 0;

    while (*p != '\0') {
        char c = *p;

        if (in_squote) {
            if (c == '\'') {
                in_squote = 0;
            }
            p++;
            continue;
        }

        if (in_dquote) {
            if (c == '\\') {
                if (p[1] == '\0') {
                    set_err(errbuf, errbuf_sz, "unclosed double quote");
                    goto fail;
                }
                p += 2;
                continue;
            }
            if (c == '"') {
                in_dquote = 0;
            }
            p++;
            continue;
        }

        if (c == '\\') {
            if (p[1] == '\0') {
                set_err(errbuf, errbuf_sz, "trailing backslash");
                goto fail;
            }
            seg_has_word = 1;
            p += 2;
            continue;
        }

        if (c == '\'') {
            in_squote = 1;
            seg_has_word = 1;
            p++;
            continue;
        }

        if (c == '"') {
            in_dquote = 1;
            seg_has_word = 1;
            p++;
            continue;
        }

        if (c == '#' && !seg_has_word) {
            break;
        }

        enum sh_sep sep = SH_SEP_END;
        size_t adv = 0;
        if (c == ';') {
            sep = SH_SEP_SEMI;
            adv = 1;
        } else if (c == '&' && p[1] == '&') {
            sep = SH_SEP_AND;
            adv = 2;
        } else if (c == '&') {
            sep = SH_SEP_BG;
            adv = 1;
        } else if (c == '|' && p[1] == '|') {
            sep = SH_SEP_OR;
            adv = 2;
        }

        if (adv > 0) {
            if (!has_non_ws(seg_start, p)) {
                const char *msg = "unexpected operator";
                if (sep == SH_SEP_SEMI) {
                    msg = "unexpected ';'";
                } else if (sep == SH_SEP_AND) {
                    msg = "unexpected '&&'";
                } else if (sep == SH_SEP_BG) {
                    msg = "unexpected '&'";
                } else if (sep == SH_SEP_OR) {
                    msg = "unexpected '||'";
                }
                set_err(errbuf, errbuf_sz, msg);
                goto fail;
            }
            if (list_push_item(out, &cap, seg_start, (size_t)(p - seg_start), sep) < 0) {
                set_err(errbuf, errbuf_sz, "out of memory");
                goto fail;
            }
            p += adv;
            seg_start = p;
            seg_has_word = 0;
            continue;
        }

        if (!is_ws(c)) {
            seg_has_word = 1;
        } else if (c == '\n') {
            seg_has_word = 0;
        }
        p++;
    }

    if (in_squote) {
        set_err(errbuf, errbuf_sz, "unclosed single quote");
        goto fail;
    }
    if (in_dquote) {
        set_err(errbuf, errbuf_sz, "unclosed double quote");
        goto fail;
    }

    if (has_non_ws(seg_start, p)) {
        if (list_push_item(out, &cap, seg_start, (size_t)(p - seg_start), SH_SEP_END) < 0) {
            set_err(errbuf, errbuf_sz, "out of memory");
            goto fail;
        }
    } else if (out->count > 0) {
        enum sh_sep last_sep = out->items[out->count - 1].sep;
        if (last_sep == SH_SEP_AND || last_sep == SH_SEP_OR) {
            set_err(errbuf, errbuf_sz, "unexpected end of line after operator");
            goto fail;
        }
    }

    return 0;

fail:
    sh_free_list(out);
    return -1;
}

void sh_free_list(struct sh_list *list) {
    if (!list) {
        return;
    }
    if (list->items) {
        for (size_t i = 0; i < list->count; i++) {
            free(list->items[i].cmd_text);
        }
        free(list->items);
    }
    list->items = NULL;
    list->count = 0;
}
