#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <linux/module.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <unistd.h>

#define MAX_DEPTH 16

static const char *mod_dir = NULL;
static char *dep_data = NULL;   /* contents of modules.dep */
static int quiet = 0;
static int dry_run = 0;
static int verbose = 0;

/* Reads a whole file into a NUL-terminated heap buffer; returns NULL on failure. */
static char *read_file(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) {
        return NULL;
    }
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    while (buf) {
        size_t n = fread(buf + len, 1, cap - len - 1, f);
        len += n;
        if (n == 0) {
            break;
        }
        if (len + 1 == cap) {
            char *bigger = realloc(buf, cap * 2);
            if (!bigger) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = bigger;
            cap *= 2;
        }
    }
    fclose(f);
    if (buf) {
        buf[len] = '\0';
    }
    return buf;
}

/* Copies a module name, mapping '-' to '_' (the kernel treats them as equal). */
static void normalize(const char *in, size_t len, char *out, size_t out_sz) {
    size_t i = 0;
    for (; i < len && i + 1 < out_sz; i++) {
        out[i] = in[i] == '-' ? '_' : in[i];
    }
    out[i] = '\0';
}

/* Extracts the normalized module name from a path such as kernel/x/usb-storage.ko.xz. */
static void name_from_path(const char *path, size_t len, char *out, size_t out_sz) {
    const char *base = path;
    for (size_t i = 0; i < len; i++) {
        if (path[i] == '/') {
            base = path + i + 1;
        }
    }
    size_t blen = (size_t)(path + len - base);
    const char *ko = memmem(base, blen, ".ko", 3);
    normalize(base, ko ? (size_t)(ko - base) : blen, out, out_sz);
}

/* Finds the modules.dep line of module name; returns a pointer to it or NULL. */
static const char *find_dep_line(const char *name) {
    for (const char *line = dep_data; line && *line != '\0';) {
        const char *colon = strchr(line, ':');
        const char *eol = strchr(line, '\n');
        if (colon && (!eol || colon < eol)) {
            char cur[64];
            name_from_path(line, (size_t)(colon - line), cur, sizeof(cur));
            if (strcmp(cur, name) == 0) {
                return line;
            }
        }
        line = eol ? eol + 1 : NULL;
    }
    return NULL;
}

/* Returns 1 if the module is already loaded (or built in with sysfs presence). */
static int is_loaded(const char *name) {
    char path[128];
    snprintf(path, sizeof(path), "/sys/module/%s/initstate", name);
    return access(path, F_OK) == 0;
}

/* Inserts one module file with finit_module(); compressed files are decompressed by the kernel. */
static int insert_module(const char *name, const char *relpath) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", mod_dir, relpath);
    if (dry_run) {
        printf("insmod %s\n", path);
        return 0;
    }
    if (is_loaded(name)) {
        return 0;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "modprobe: cannot open %s: %s\n", path, strerror(errno));
        return -1;
    }
    int flags = strstr(relpath, ".ko.") ? MODULE_INIT_COMPRESSED_FILE : 0;
    long rc = syscall(SYS_finit_module, fd, "", flags);
    int err = errno;
    close(fd);
    if (rc != 0 && err != EEXIST) {
        fprintf(stderr, "modprobe: could not insert '%s': %s\n", name, strerror(err));
        return -1;
    }
    if (verbose) {
        printf("modprobe: loaded %s\n", name);
    }
    return 0;
}

/* Loads module name after recursively loading its dependencies from modules.dep. */
static int load_module(const char *name, int depth) {
    if (depth > MAX_DEPTH) {
        fprintf(stderr, "modprobe: dependency loop at '%s'\n", name);
        return -1;
    }
    const char *line = find_dep_line(name);
    if (!line) {
        return -1;
    }
    const char *colon = strchr(line, ':');
    const char *eol = strchr(line, '\n');
    if (!eol) {
        eol = line + strlen(line);
    }

    for (const char *p = colon + 1; p < eol;) {
        while (p < eol && *p == ' ') {
            p++;
        }
        const char *start = p;
        while (p < eol && *p != ' ') {
            p++;
        }
        if (p > start) {
            char dep[64];
            name_from_path(start, (size_t)(p - start), dep, sizeof(dep));
            if (load_module(dep, depth + 1) < 0) {
                return -1;
            }
        }
    }

    char relpath[256];
    size_t rlen = (size_t)(colon - line);
    if (rlen >= sizeof(relpath)) {
        return -1;
    }
    memcpy(relpath, line, rlen);
    relpath[rlen] = '\0';
    return insert_module(name, relpath);
}

/* Returns 1 if name is compiled into the kernel (listed in modules.builtin). */
static int is_builtin(const char *name) {
    char path[512];
    snprintf(path, sizeof(path), "%s/modules.builtin", mod_dir);
    FILE *f = fopen(path, "r");
    if (!f) {
        return 0;
    }
    char line[256], cur[64];
    int found = 0;
    while (!found && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = '\0';
        name_from_path(line, strlen(line), cur, sizeof(cur));
        found = strcmp(cur, name) == 0;
    }
    fclose(f);
    return found;
}

/* Loads every module whose modules.alias pattern matches alias. Returns matches or -1. */
static int load_by_alias(const char *alias) {
    char path[512];
    snprintf(path, sizeof(path), "%s/modules.alias", mod_dir);
    FILE *f = fopen(path, "r");
    if (!f) {
        return 0;
    }
    char line[512], pattern[384], module[64];
    int matched = 0, failed = 0;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "alias %383s %63s", pattern, module) != 2) {
            continue;
        }
        if (fnmatch(pattern, alias, 0) == 0) {
            char name[64];
            normalize(module, strlen(module), name, sizeof(name));
            matched++;
            if (load_module(name, 0) < 0) {
                failed = 1;
            }
        }
    }
    fclose(f);
    return failed ? -1 : matched;
}

/* Resolves one argument (module name or alias) and loads it. Returns 0 on success. */
static int modprobe_one(const char *arg) {
    char name[256];
    normalize(arg, strlen(arg), name, sizeof(name));
    if (find_dep_line(name)) {
        return load_module(name, 0);
    }
    if (is_builtin(name)) {
        return 0;
    }
    int rc = load_by_alias(arg);
    if (rc > 0) {
        return 0;
    }
    if (rc == 0 && !quiet) {
        fprintf(stderr, "modprobe: module '%s' not found\n", arg);
    }
    return -1;
}

int main(int argc, char **argv) {
    static char default_dir[300];
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        } else if (strcmp(argv[i], "-q") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "-n") == 0) {
            dry_run = 1;
        } else if (strcmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (strcmp(argv[i], "-d") == 0 && i + 1 < argc) {
            mod_dir = argv[++i];
        } else {
            break;
        }
    }
    if (i >= argc) {
        fprintf(stderr, "Usage: modprobe [-q] [-n] [-v] [-d MODDIR] NAME|ALIAS...\n");
        return 1;
    }

    if (!mod_dir) {
        struct utsname u;
        if (uname(&u) < 0) {
            perror("modprobe: uname");
            return 1;
        }
        snprintf(default_dir, sizeof(default_dir), "/lib/modules/%s", u.release);
        mod_dir = default_dir;
    }

    char dep_path[512];
    snprintf(dep_path, sizeof(dep_path), "%s/modules.dep", mod_dir);
    dep_data = read_file(dep_path);
    if (!dep_data) {
        if (!quiet) {
            fprintf(stderr, "modprobe: cannot read %s: %s\n", dep_path, strerror(errno));
        }
        return 1;
    }

    int status = 0;
    for (; i < argc; i++) {
        if (modprobe_one(argv[i]) < 0) {
            status = 1;
        }
    }
    free(dep_data);
    return status;
}
