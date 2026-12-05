#include "service.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

/* Trims leading and trailing ASCII whitespace in-place and returns the start pointer. */
static char *trim_whitespace(char *s) {
    while (*s && isspace((unsigned char)*s)) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1])) {
        s[--len] = '\0';
    }
    return s;
}

/* Copies src safely into dst of size dst_size; returns 0 on fit, -1 if truncated. */
static int copy_str(char *dst, size_t dst_size, const char *src) {
    size_t len = strlen(src);
    if (len >= dst_size) {
        return -1;
    }
    memcpy(dst, src, len + 1);
    return 0;
}

/* Extracts the default service name from a unit path (stem without .conf). */
static void default_name_from_path(const char *path, char *out, size_t out_size) {
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;

    size_t len = strlen(base);
    if (len > 5 && strcmp(base + len - 5, ".conf") == 0) {
        len -= 5;
    }
    if (len >= out_size) {
        len = out_size - 1;
    }
    memcpy(out, base, len);
    out[len] = '\0';
}

/* Parses a whitespace-separated after= dependency list. */
static int parse_after_list(const char *val, struct service_def *out) {
    char buf[SVC_EXEC_MAX];
    if (copy_str(buf, sizeof(buf), val) < 0) {
        return -1;
    }

    char *cursor = buf;
    while (*cursor) {
        while (*cursor && isspace((unsigned char)*cursor)) {
            cursor++;
        }
        if (!*cursor) {
            break;
        }
        char *start = cursor;
        while (*cursor && !isspace((unsigned char)*cursor)) {
            cursor++;
        }
        if (*cursor) {
            *cursor++ = '\0';
        }
        if (out->after_count >= SVC_DEPS_MAX) {
            return -1;
        }
        if (copy_str(out->after[out->after_count], SVC_NAME_MAX, start) < 0) {
            return -1;
        }
        out->after_count++;
    }
    return 0;
}

int service_parse_file(const char *path, struct service_def *out) {
    if (!path || !out) {
        return -1;
    }

    FILE *f = fopen(path, "r");
    if (!f) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    default_name_from_path(path, out->name, sizeof(out->name));
    out->restart = RESTART_ALWAYS;

    char line[512];
    int ok = 1;
    while (fgets(line, sizeof(line), f)) {
        char *trimmed = trim_whitespace(line);
        if (trimmed[0] == '\0' || trimmed[0] == '#') {
            continue;
        }

        char *eq = strchr(trimmed, '=');
        if (!eq) {
            ok = 0;
            break;
        }
        *eq = '\0';
        char *key = trim_whitespace(trimmed);
        char *val = trim_whitespace(eq + 1);

        if (strcmp(key, "name") == 0) {
            if (val[0] == '\0' || copy_str(out->name, sizeof(out->name), val) < 0) {
                ok = 0;
                break;
            }
        } else if (strcmp(key, "exec") == 0) {
            if (val[0] == '\0' || copy_str(out->exec, sizeof(out->exec), val) < 0) {
                ok = 0;
                break;
            }
        } else if (strcmp(key, "tty") == 0) {
            if (copy_str(out->tty, sizeof(out->tty), val) < 0) {
                ok = 0;
                break;
            }
        } else if (strcmp(key, "restart") == 0) {
            if (strcmp(val, "always") == 0) {
                out->restart = RESTART_ALWAYS;
            } else if (strcmp(val, "on-failure") == 0) {
                out->restart = RESTART_ON_FAILURE;
            } else if (strcmp(val, "never") == 0) {
                out->restart = RESTART_NEVER;
            } else {
                ok = 0;
                break;
            }
        } else if (strcmp(key, "after") == 0) {
            if (parse_after_list(val, out) < 0) {
                ok = 0;
                break;
            }
        } else if (strcmp(key, "condition") == 0) {
            if (strcmp(val, "always") == 0) {
                out->condition = COND_ALWAYS;
            } else if (strcmp(val, "graphics") == 0) {
                out->condition = COND_GRAPHICS;
            } else if (strcmp(val, "text") == 0) {
                out->condition = COND_TEXT;
            } else {
                ok = 0;
                break;
            }
        } else {
            ok = 0;
            break;
        }
    }

    fclose(f);
    if (!ok || out->name[0] == '\0' || out->exec[0] == '\0') {
        return -1;
    }
    return 0;
}

static int compare_runtime_by_name(const void *a, const void *b) {
    const struct service_runtime *sa = (const struct service_runtime *)a;
    const struct service_runtime *sb = (const struct service_runtime *)b;
    return strcmp(sa->def.name, sb->def.name);
}

int service_load_dir(const char *dirpath, struct service_runtime *list, size_t max_count,
                     size_t *out_count) {
    if (!dirpath || !list || !out_count) {
        return -1;
    }
    *out_count = 0;

    DIR *dir = opendir(dirpath);
    if (!dir) {
        return -1;
    }

    size_t count = 0;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && count < max_count) {
        const char *name = entry->d_name;
        size_t len = strlen(name);
        if (len <= 5 || strcmp(name + len - 5, ".conf") != 0) {
            continue;
        }

        char full_path[512];
        int n = snprintf(full_path, sizeof(full_path), "%s/%s", dirpath, name);
        if (n <= 0 || (size_t)n >= sizeof(full_path)) {
            continue;
        }

        struct service_def def;
        if (service_parse_file(full_path, &def) == 0) {
            memset(&list[count], 0, sizeof(list[count]));
            list[count].def = def;
            list[count].state = SVC_STOPPED;
            list[count].pid = -1;
            count++;
        }
    }

    closedir(dir);
    if (count > 1) {
        qsort(list, count, sizeof(list[0]), compare_runtime_by_name);
    }
    *out_count = count;
    return 0;
}

int service_split_args(const char *exec_line, char *buf, size_t buf_size, char *argv[],
                       size_t max_args) {
    if (!exec_line || !buf || !argv || max_args < 2) {
        return -1;
    }
    if (copy_str(buf, buf_size, exec_line) < 0) {
        return -1;
    }

    size_t argc = 0;
    char *cursor = buf;
    while (*cursor) {
        while (*cursor && isspace((unsigned char)*cursor)) {
            cursor++;
        }
        if (!*cursor) {
            break;
        }
        if (argc + 1 >= max_args) {
            return -1;
        }
        argv[argc++] = cursor;
        while (*cursor && !isspace((unsigned char)*cursor)) {
            cursor++;
        }
        if (*cursor) {
            *cursor++ = '\0';
        }
    }

    if (argc == 0) {
        return -1;
    }
    argv[argc] = NULL;
    return (int)argc;
}

/* Finds the index of a service by name, or -1 if absent. */
static ssize_t find_service_index(const struct service_runtime *list, size_t count,
                                  const char *name) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list[i].def.name, name) == 0) {
            return (ssize_t)i;
        }
    }
    return -1;
}

int service_deps_ready(const struct service_runtime *list, size_t count, size_t idx) {
    if (!list || idx >= count) {
        return 0;
    }

    const struct service_def *def = &list[idx].def;
    for (size_t d = 0; d < def->after_count; d++) {
        ssize_t dep_idx = find_service_index(list, count, def->after[d]);
        if (dep_idx < 0) {
            continue;
        }
        if (list[dep_idx].state == SVC_STOPPED) {
            return 0;
        }
    }
    return 1;
}

/* Depth-first cycle detection helper: colors 0=unvisited, 1=visiting, 2=visited. */
static int dfs_has_cycle(const struct service_runtime *list, size_t count, size_t idx,
                         int *color) {
    color[idx] = 1;
    const struct service_def *def = &list[idx].def;
    for (size_t d = 0; d < def->after_count; d++) {
        ssize_t dep_idx = find_service_index(list, count, def->after[d]);
        if (dep_idx < 0) {
            continue;
        }
        if (color[dep_idx] == 1) {
            return 1;
        }
        if (color[dep_idx] == 0 && dfs_has_cycle(list, count, (size_t)dep_idx, color)) {
            return 1;
        }
    }
    color[idx] = 2;
    return 0;
}

int service_has_cycle(const struct service_runtime *list, size_t count) {
    if (!list || count == 0 || count > SVC_MAX_SERVICES) {
        return 0;
    }

    int color[SVC_MAX_SERVICES];
    memset(color, 0, sizeof(color));
    for (size_t i = 0; i < count; i++) {
        if (color[i] == 0 && dfs_has_cycle(list, count, i, color)) {
            return 1;
        }
    }
    return 0;
}

int service_condition_matches(enum service_condition cond, int graphics_available) {
    switch (cond) {
    case COND_ALWAYS:
        return 1;
    case COND_GRAPHICS:
        return graphics_available != 0;
    case COND_TEXT:
        return graphics_available == 0;
    default:
        return 0;
    }
}

int service_should_restart(enum restart_policy policy, int wait_status) {
    switch (policy) {
    case RESTART_ALWAYS:
        return 1;
    case RESTART_ON_FAILURE:
        if (WIFSIGNALED(wait_status)) {
            return 1;
        }
        if (WIFEXITED(wait_status) && WEXITSTATUS(wait_status) != 0) {
            return 1;
        }
        return 0;
    case RESTART_NEVER:
    default:
        return 0;
    }
}

int service_next_backoff_ms(int current_backoff_ms, long long uptime_ms) {
    if (uptime_ms >= SVC_STABLE_UPTIME_MS) {
        return SVC_BACKOFF_MIN_MS;
    }
    if (current_backoff_ms <= 0) {
        return SVC_BACKOFF_MIN_MS;
    }
    int doubled = current_backoff_ms * 2;
    return doubled > SVC_BACKOFF_MAX_MS ? SVC_BACKOFF_MAX_MS : doubled;
}

void service_on_exit(struct service_runtime *svc, int wait_status, long long now_ms) {
    if (!svc) {
        return;
    }
    svc->pid = -1;
    svc->last_status = wait_status;

    if (!service_should_restart(svc->def.restart, wait_status)) {
        svc->state = SVC_DONE;
        return;
    }

    long long uptime_ms = now_ms - svc->started_at_ms;
    svc->backoff_ms = service_next_backoff_ms(svc->backoff_ms, uptime_ms);
    svc->next_start_ms = now_ms + svc->backoff_ms;
    svc->state = SVC_BACKOFF;
    svc->restart_count++;
}

long long service_next_wakeup_ms(const struct service_runtime *list, size_t count) {
    long long earliest = -1;
    for (size_t i = 0; i < count; i++) {
        if (list[i].state == SVC_BACKOFF) {
            if (earliest < 0 || list[i].next_start_ms < earliest) {
                earliest = list[i].next_start_ms;
            }
        }
    }
    return earliest;
}
