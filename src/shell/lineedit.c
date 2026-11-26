#define _POSIX_C_SOURCE 200809L

#include "lineedit.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

struct line_buf {
    char *data;
    size_t len;
    size_t cap;
    size_t pos;
};

static int lb_ensure(struct line_buf *lb, size_t needed) {
    if (lb->data && needed <= lb->cap) {
        return 0;
    }
    size_t new_cap = lb->cap == 0 ? 64 : lb->cap;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    char *tmp = realloc(lb->data, new_cap);
    if (!tmp) {
        return -1;
    }
    lb->data = tmp;
    lb->cap = new_cap;
    return 0;
}

static int lb_set(struct line_buf *lb, const char *s) {
    size_t slen = s ? strlen(s) : 0;
    if (lb_ensure(lb, slen + 1) < 0 || !lb->data) {
        return -1;
    }
    if (slen > 0) {
        memcpy(lb->data, s, slen);
    }
    lb->data[slen] = '\0';
    lb->len = slen;
    lb->pos = slen;
    return 0;
}

static int lb_insert(struct line_buf *lb, const char *s, size_t n) {
    if (n == 0) {
        return 0;
    }
    if (lb_ensure(lb, lb->len + n + 1) < 0 || !lb->data) {
        return -1;
    }
    memmove(lb->data + lb->pos + n, lb->data + lb->pos, lb->len - lb->pos + 1);
    memcpy(lb->data + lb->pos, s, n);
    lb->len += n;
    lb->pos += n;
    return 0;
}

static void lb_delete_range(struct line_buf *lb, size_t start, size_t end) {
    if (!lb->data || start >= end || end > lb->len) {
        return;
    }
    size_t del = end - start;
    memmove(lb->data + start, lb->data + end, lb->len - end + 1);
    lb->len -= del;
    if (lb->pos > start) {
        lb->pos = (lb->pos >= end) ? (lb->pos - del) : start;
    }
}

/* Returns 1 for a UTF-8 continuation byte (10xxxxxx). */
static int is_utf8_cont(char c) {
    return ((unsigned char)c & 0xC0) == 0x80;
}

/* Returns the byte offset where the (UTF-8) character before pos starts. */
static size_t lb_prev_char(const struct line_buf *lb, size_t pos) {
    if (pos == 0) {
        return 0;
    }
    pos--;
    while (pos > 0 && is_utf8_cont(lb->data[pos])) {
        pos--;
    }
    return pos;
}

/* Returns the byte offset just after the (UTF-8) character that starts at pos. */
static size_t lb_next_char(const struct line_buf *lb, size_t pos) {
    if (pos >= lb->len) {
        return lb->len;
    }
    pos++;
    while (pos < lb->len && is_utf8_cont(lb->data[pos])) {
        pos++;
    }
    return pos;
}

static void write_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        off += (size_t)n;
    }
}

static void write_str(int fd, const char *s) {
    write_all(fd, s, strlen(s));
}

static void redraw_line(int out_fd, const char *prompt, const struct line_buf *lb) {
    write_str(out_fd, "\r");
    write_str(out_fd, prompt);
    if (lb->len > 0) {
        write_all(out_fd, lb->data, lb->len);
    }
    write_str(out_fd, "\x1b[K");
    size_t chars_after = 0;
    for (size_t i = lb->pos; i < lb->len; i++) {
        chars_after += !is_utf8_cont(lb->data[i]);
    }
    if (chars_after > 0) {
        char seq[32];
        int n = snprintf(seq, sizeof(seq), "\x1b[%zuD", chars_after);
        if (n > 0) {
            write_all(out_fd, seq, (size_t)n);
        }
    }
}

static int cmp_str_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static int comp_push(struct sh_completions *out, size_t *cap, const char *s) {
    char *copy = strdup(s);
    if (!copy) {
        return -1;
    }
    if (out->count >= *cap) {
        size_t new_cap = *cap == 0 ? 16 : (*cap) * 2;
        char **tmp = realloc(out->items, new_cap * sizeof(char *));
        if (!tmp) {
            free(copy);
            return -1;
        }
        out->items = tmp;
        *cap = new_cap;
    }
    out->items[out->count++] = copy;
    return 0;
}

static void comp_sort_and_dedup(struct sh_completions *out) {
    if (out->count == 0) {
        out->lcp_len = 0;
        return;
    }
    qsort(out->items, out->count, sizeof(char *), cmp_str_ptr);

    size_t write_idx = 1;
    for (size_t i = 1; i < out->count; i++) {
        if (strcmp(out->items[i], out->items[write_idx - 1]) == 0) {
            free(out->items[i]);
        } else {
            out->items[write_idx++] = out->items[i];
        }
    }
    out->count = write_idx;

    size_t lcp = strlen(out->items[0]);
    for (size_t i = 1; i < out->count; i++) {
        size_t j = 0;
        while (j < lcp && out->items[0][j] == out->items[i][j]) {
            j++;
        }
        lcp = j;
    }
    out->lcp_len = lcp;
}

static int is_cmd_separator(char c) {
    return c == ';' || c == '|' || c == '&';
}

static int is_command_position(const char *line, size_t word_start) {
    size_t i = word_start;
    while (i > 0 && (line[i - 1] == ' ' || line[i - 1] == '\t')) {
        i--;
    }
    if (i == 0) {
        return 1;
    }
    return is_cmd_separator(line[i - 1]);
}

static int collect_path_matches(const char *word, size_t word_len, struct sh_completions *out,
                                size_t *cap) {
    const char *slash = NULL;
    for (size_t i = word_len; i > 0; i--) {
        if (word[i - 1] == '/') {
            slash = word + i - 1;
            break;
        }
    }

    char dir_path[512];
    const char *dir_prefix = "";
    size_t dir_prefix_len = 0;
    const char *base_prefix = word;
    size_t base_len = word_len;

    if (slash) {
        dir_prefix = word;
        dir_prefix_len = (size_t)(slash - word) + 1;
        base_prefix = slash + 1;
        base_len = word_len - dir_prefix_len;
        if (dir_prefix_len == 1) {
            snprintf(dir_path, sizeof(dir_path), "/");
        } else {
            snprintf(dir_path, sizeof(dir_path), "%.*s", (int)(dir_prefix_len - 1), word);
        }
    } else {
        snprintf(dir_path, sizeof(dir_path), ".");
    }

    DIR *d = opendir(dir_path);
    if (!d) {
        return 0;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
            continue;
        }
        if (name[0] == '.' && (base_len == 0 || base_prefix[0] != '.')) {
            continue;
        }
        if (strncmp(name, base_prefix, base_len) != 0) {
            continue;
        }

        char full[768];
        if (strcmp(dir_path, "/") == 0) {
            snprintf(full, sizeof(full), "/%s", name);
        } else {
            snprintf(full, sizeof(full), "%s/%s", dir_path, name);
        }
        struct stat st;
        int is_dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));

        char cand[768];
        int n = snprintf(cand, sizeof(cand), "%.*s%s%s", (int)dir_prefix_len, dir_prefix,
                         name, is_dir ? "/" : "");
        if (n > 0 && (size_t)n < sizeof(cand)) {
            if (comp_push(out, cap, cand) < 0) {
                closedir(d);
                return -1;
            }
        }
    }
    closedir(d);
    return 0;
}

static int collect_command_matches(const char *prefix, size_t prefix_len,
                                   const char *const *builtins, size_t builtin_count,
                                   struct sh_completions *out, size_t *cap) {
    for (size_t i = 0; i < builtin_count; i++) {
        if (strncmp(builtins[i], prefix, prefix_len) == 0) {
            if (comp_push(out, cap, builtins[i]) < 0) {
                return -1;
            }
        }
    }

    const char *path_env = getenv("PATH");
    if (!path_env) {
        return 0;
    }

    const char *p = path_env;
    while (1) {
        const char *colon = strchr(p, ':');
        size_t dir_len = colon ? (size_t)(colon - p) : strlen(p);

        char dir[512];
        if (dir_len == 0) {
            snprintf(dir, sizeof(dir), ".");
        } else {
            snprintf(dir, sizeof(dir), "%.*s", (int)dir_len, p);
        }

        DIR *d = opendir(dir);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                const char *name = ent->d_name;
                if (name[0] == '.' && (prefix_len == 0 || prefix[0] != '.')) {
                    continue;
                }
                if (strncmp(name, prefix, prefix_len) != 0) {
                    continue;
                }
                char full[768];
                snprintf(full, sizeof(full), "%s/%s", dir, name);
                struct stat st;
                if (stat(full, &st) == 0 && !S_ISDIR(st.st_mode) && access(full, X_OK) == 0) {
                    if (comp_push(out, cap, name) < 0) {
                        closedir(d);
                        return -1;
                    }
                }
            }
            closedir(d);
        }

        if (!colon) {
            break;
        }
        p = colon + 1;
    }
    return 0;
}

int sh_complete_word(const char *line, size_t cursor, const char *const *builtins,
                     size_t builtin_count, size_t *word_start_out,
                     struct sh_completions *out) {
    if (!line || !out) {
        return -1;
    }
    out->items = NULL;
    out->count = 0;
    out->lcp_len = 0;

    size_t start = cursor;
    while (start > 0) {
        char prev = line[start - 1];
        if (prev == ' ' || prev == '\t' || is_cmd_separator(prev) || prev == '<' || prev == '>') {
            break;
        }
        start--;
    }
    if (word_start_out) {
        *word_start_out = start;
    }

    size_t word_len = cursor - start;
    char *word = malloc(word_len + 1);
    if (!word) {
        return -1;
    }
    if (word_len > 0) {
        memcpy(word, line + start, word_len);
    }
    word[word_len] = '\0';

    size_t cap = 0;
    int rc = 0;
    if (strchr(word, '/') == NULL && is_command_position(line, start)) {
        rc = collect_command_matches(word, word_len, builtins, builtin_count, out, &cap);
    } else {
        rc = collect_path_matches(word, word_len, out, &cap);
    }
    free(word);

    if (rc < 0) {
        sh_free_completions(out);
        return -1;
    }

    comp_sort_and_dedup(out);
    return 0;
}

void sh_free_completions(struct sh_completions *comp) {
    if (!comp) {
        return;
    }
    if (comp->items) {
        for (size_t i = 0; i < comp->count; i++) {
            free(comp->items[i]);
        }
        free(comp->items);
    }
    comp->items = NULL;
    comp->count = 0;
    comp->lcp_len = 0;
}

static void handle_tab_completion(int out_fd, const char *prompt, struct line_buf *lb,
                                  const char *const *builtins, size_t builtin_count) {
    const char *cur_line = lb->data ? lb->data : "";
    size_t word_start = 0;
    struct sh_completions comp;
    if (sh_complete_word(cur_line, lb->pos, builtins, builtin_count, &word_start, &comp) < 0) {
        return;
    }

    if (comp.count == 0) {
        write_str(out_fd, "\a");
        sh_free_completions(&comp);
        return;
    }

    size_t typed_len = lb->pos - word_start;
    if (comp.count == 1) {
        const char *match = comp.items[0];
        size_t mlen = strlen(match);
        lb_delete_range(lb, word_start, lb->pos);
        lb_insert(lb, match, mlen);
        if (mlen == 0 || match[mlen - 1] != '/') {
            lb_insert(lb, " ", 1);
        }
        redraw_line(out_fd, prompt, lb);
    } else if (comp.lcp_len > typed_len) {
        lb_delete_range(lb, word_start, lb->pos);
        lb_insert(lb, comp.items[0], comp.lcp_len);
        redraw_line(out_fd, prompt, lb);
    } else {
        write_str(out_fd, "\n");
        for (size_t i = 0; i < comp.count; i++) {
            write_str(out_fd, comp.items[i]);
            if (i + 1 < comp.count) {
                write_str(out_fd, "  ");
            }
        }
        write_str(out_fd, "\n");
        redraw_line(out_fd, prompt, lb);
    }

    sh_free_completions(&comp);
}

static int read_byte(int fd, unsigned char *out) {
    while (1) {
        ssize_t n = read(fd, out, 1);
        if (n == 1) {
            return 1;
        }
        if (n == 0) {
            return 0;
        }
        if (errno == EINTR) {
            continue;
        }
        return -1;
    }
}

char *sh_readline_fd(int in_fd, int out_fd, const char *prompt, char *const *history,
                     size_t history_count, const char *const *builtins, size_t builtin_count) {
    struct termios orig_termios;
    int is_tty = isatty(in_fd);
    if (is_tty && tcgetattr(in_fd, &orig_termios) == 0) {
        struct termios raw = orig_termios;
        raw.c_iflag &= (tcflag_t)~(ICRNL | IXON | BRKINT | INPCK | ISTRIP);
        raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(in_fd, TCSAFLUSH, &raw);
    } else {
        is_tty = 0;
    }

    struct line_buf lb = {0};
    if (lb_ensure(&lb, 64) < 0 || !lb.data) {
        if (is_tty) {
            tcsetattr(in_fd, TCSAFLUSH, &orig_termios);
        }
        return NULL;
    }
    lb.data[0] = '\0';

    size_t hist_idx = history_count;
    char *saved_draft = NULL;

    write_str(out_fd, prompt);

    while (1) {
        unsigned char c = 0;
        int rc = read_byte(in_fd, &c);
        if (rc <= 0) {
            free(saved_draft);
            if (is_tty) {
                tcsetattr(in_fd, TCSAFLUSH, &orig_termios);
            }
            if (lb.len == 0) {
                free(lb.data);
                return NULL;
            }
            return lb.data;
        }

        if (c == '\r' || c == '\n') {
            write_str(out_fd, "\n");
            break;
        }

        if (c == 3) { /* Ctrl+C */
            write_str(out_fd, "^C\n");
            lb_set(&lb, "");
            break;
        }

        if (c == 4) { /* Ctrl+D */
            if (lb.len == 0) {
                write_str(out_fd, "\n");
                free(saved_draft);
                free(lb.data);
                if (is_tty) {
                    tcsetattr(in_fd, TCSAFLUSH, &orig_termios);
                }
                return NULL;
            }
            if (lb.pos < lb.len) {
                lb_delete_range(&lb, lb.pos, lb_next_char(&lb, lb.pos));
                redraw_line(out_fd, prompt, &lb);
            }
            continue;
        }

        if (c == 127 || c == 8) { /* Backspace / Ctrl+H */
            if (lb.pos > 0) {
                lb_delete_range(&lb, lb_prev_char(&lb, lb.pos), lb.pos);
                redraw_line(out_fd, prompt, &lb);
            }
            continue;
        }

        if (c == '\t') {
            handle_tab_completion(out_fd, prompt, &lb, builtins, builtin_count);
            continue;
        }

        if (c == 1) { /* Ctrl+A */
            lb.pos = 0;
            redraw_line(out_fd, prompt, &lb);
            continue;
        }

        if (c == 5) { /* Ctrl+E */
            lb.pos = lb.len;
            redraw_line(out_fd, prompt, &lb);
            continue;
        }

        if (c == 11) { /* Ctrl+K */
            lb_delete_range(&lb, lb.pos, lb.len);
            redraw_line(out_fd, prompt, &lb);
            continue;
        }

        if (c == 21) { /* Ctrl+U */
            lb_delete_range(&lb, 0, lb.pos);
            redraw_line(out_fd, prompt, &lb);
            continue;
        }

        if (c == 12) { /* Ctrl+L */
            write_str(out_fd, "\x1b[2J\x1b[H");
            redraw_line(out_fd, prompt, &lb);
            continue;
        }

        if (c == 27) { /* ESC sequence */
            unsigned char seq0 = 0;
            unsigned char seq1 = 0;
            if (read_byte(in_fd, &seq0) <= 0 || read_byte(in_fd, &seq1) <= 0) {
                continue;
            }
            if (seq0 == '[' || seq0 == 'O') {
                if (seq1 == 'A') { /* Up */
                    if (history_count > 0 && hist_idx > 0) {
                        if (hist_idx == history_count) {
                            free(saved_draft);
                            saved_draft = strdup(lb.data ? lb.data : "");
                        }
                        hist_idx--;
                        lb_set(&lb, history[hist_idx]);
                        redraw_line(out_fd, prompt, &lb);
                    }
                } else if (seq1 == 'B') { /* Down */
                    if (hist_idx < history_count) {
                        hist_idx++;
                        if (hist_idx == history_count) {
                            lb_set(&lb, saved_draft ? saved_draft : "");
                        } else {
                            lb_set(&lb, history[hist_idx]);
                        }
                        redraw_line(out_fd, prompt, &lb);
                    }
                } else if (seq1 == 'C') { /* Right */
                    if (lb.pos < lb.len) {
                        lb.pos = lb_next_char(&lb, lb.pos);
                        redraw_line(out_fd, prompt, &lb);
                    }
                } else if (seq1 == 'D') { /* Left */
                    if (lb.pos > 0) {
                        lb.pos = lb_prev_char(&lb, lb.pos);
                        redraw_line(out_fd, prompt, &lb);
                    }
                } else if (seq1 == 'H') { /* Home */
                    lb.pos = 0;
                    redraw_line(out_fd, prompt, &lb);
                } else if (seq1 == 'F') { /* End */
                    lb.pos = lb.len;
                    redraw_line(out_fd, prompt, &lb);
                } else if (seq1 >= '1' && seq1 <= '6') {
                    unsigned char tilde = 0;
                    if (read_byte(in_fd, &tilde) > 0 && tilde == '~') {
                        if (seq1 == '1') {
                            lb.pos = 0;
                        } else if (seq1 == '4') {
                            lb.pos = lb.len;
                        } else if (seq1 == '3' && lb.pos < lb.len) {
                            lb_delete_range(&lb, lb.pos, lb_next_char(&lb, lb.pos));
                        }
                        redraw_line(out_fd, prompt, &lb);
                    }
                }
            }
            continue;
        }

        if ((c >= 0x20 && c < 0x7f) || c >= 0x80) { /* printable ASCII or UTF-8 bytes */
            char ch = (char)c;
            if (lb.pos == lb.len) {
                if (lb_insert(&lb, &ch, 1) == 0) {
                    write_all(out_fd, &ch, 1);
                }
            } else {
                if (lb_insert(&lb, &ch, 1) == 0) {
                    redraw_line(out_fd, prompt, &lb);
                }
            }
        }
    }

    free(saved_draft);
    if (is_tty) {
        tcsetattr(in_fd, TCSAFLUSH, &orig_termios);
    }
    return lb.data ? lb.data : strdup("");
}
