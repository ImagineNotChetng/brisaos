#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct ls_opts {
    int show_all;
    int long_fmt;
};

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void format_mode(mode_t m, char out[11]) {
    out[0] = S_ISDIR(m) ? 'd' : (S_ISLNK(m) ? 'l' : (S_ISCHR(m) ? 'c' : (S_ISBLK(m) ? 'b' : '-')));
    out[1] = (m & S_IRUSR) ? 'r' : '-';
    out[2] = (m & S_IWUSR) ? 'w' : '-';
    out[3] = (m & S_IXUSR) ? 'x' : '-';
    out[4] = (m & S_IRGRP) ? 'r' : '-';
    out[5] = (m & S_IWGRP) ? 'w' : '-';
    out[6] = (m & S_IXGRP) ? 'x' : '-';
    out[7] = (m & S_IROTH) ? 'r' : '-';
    out[8] = (m & S_IWOTH) ? 'w' : '-';
    out[9] = (m & S_IXOTH) ? 'x' : '-';
    out[10] = '\0';
}

static void print_entry(const char *full_path, const char *name, const struct ls_opts *opts) {
    struct stat st;
    int have_st = (lstat(full_path, &st) == 0);

    if (opts->long_fmt && have_st) {
        char mbuf[11];
        format_mode(st.st_mode, mbuf);
        printf("%s %3lu %8lld %s%s\n", mbuf, (unsigned long)st.st_nlink,
               (long long)st.st_size, name, S_ISDIR(st.st_mode) ? "/" : "");
        return;
    }

    if (have_st && S_ISDIR(st.st_mode)) {
        printf("%s/\n", name);
    } else {
        printf("%s\n", name);
    }
}

static int list_path(const char *path, const struct ls_opts *opts, int show_header) {
    struct stat st;
    if (lstat(path, &st) < 0) {
        fprintf(stderr, "ls: cannot access '%s': %s\n", path, strerror(errno));
        return 1;
    }

    if (!S_ISDIR(st.st_mode)) {
        print_entry(path, path, opts);
        return 0;
    }

    DIR *dir = opendir(path);
    if (!dir) {
        fprintf(stderr, "ls: cannot open directory '%s': %s\n", path, strerror(errno));
        return 1;
    }

    if (show_header) {
        printf("%s:\n", path);
    }

    char **names = NULL;
    size_t count = 0;
    size_t cap = 0;
    struct dirent *ent;

    while ((ent = readdir(dir)) != NULL) {
        if (!opts->show_all && ent->d_name[0] == '.') {
            continue;
        }
        char *copy = strdup(ent->d_name);
        if (!copy) {
            closedir(dir);
            for (size_t i = 0; i < count; i++) {
                free(names[i]);
            }
            free(names);
            return 1;
        }
        if (count >= cap) {
            size_t new_cap = cap == 0 ? 32 : cap * 2;
            char **tmp = realloc(names, new_cap * sizeof(char *));
            if (!tmp) {
                free(copy);
                closedir(dir);
                for (size_t i = 0; i < count; i++) {
                    free(names[i]);
                }
                free(names);
                return 1;
            }
            names = tmp;
            cap = new_cap;
        }
        names[count++] = copy;
    }
    closedir(dir);

    if (count > 0) {
        qsort(names, count, sizeof(char *), cmp_str);
    }

    for (size_t i = 0; i < count; i++) {
        char full[1024];
        if (strcmp(path, "/") == 0) {
            snprintf(full, sizeof(full), "/%s", names[i]);
        } else {
            snprintf(full, sizeof(full), "%s/%s", path, names[i]);
        }
        print_entry(full, names[i], opts);
        free(names[i]);
    }
    free(names);
    return 0;
}

int main(int argc, char **argv) {
    struct ls_opts opts = {0};
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 'a':
                opts.show_all = 1;
                break;
            case 'l':
                opts.long_fmt = 1;
                break;
            case '1':
                break;
            default:
                fprintf(stderr, "ls: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    if (idx >= argc) {
        return list_path(".", &opts, 0);
    }

    int multi = (argc - idx) > 1;
    int rc = 0;
    for (int i = idx; i < argc; i++) {
        if (list_path(argv[i], &opts, multi) != 0) {
            rc = 1;
        }
        if (multi && i + 1 < argc) {
            putchar('\n');
        }
    }
    return rc;
}
