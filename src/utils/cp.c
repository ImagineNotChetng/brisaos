#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? (s + 1) : path;
}

static int copy_file_contents(const char *src, const char *dst, mode_t mode, int force) {
    int in_fd = open(src, O_RDONLY);
    if (in_fd < 0) {
        fprintf(stderr, "cp: cannot open '%s': %s\n", src, strerror(errno));
        return 1;
    }

    int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
    if (out_fd < 0 && force) {
        unlink(dst);
        out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777);
    }
    if (out_fd < 0) {
        fprintf(stderr, "cp: cannot create '%s': %s\n", dst, strerror(errno));
        close(in_fd);
        return 1;
    }

    char buf[8192];
    ssize_t n;
    int rc = 0;
    while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out_fd, buf + off, (size_t)(n - off));
            if (w < 0) {
                fprintf(stderr, "cp: write error on '%s': %s\n", dst, strerror(errno));
                rc = 1;
                break;
            }
            off += w;
        }
        if (rc != 0) {
            break;
        }
    }
    if (n < 0) {
        fprintf(stderr, "cp: read error on '%s': %s\n", src, strerror(errno));
        rc = 1;
    }

    close(in_fd);
    if (close(out_fd) < 0) {
        rc = 1;
    }
    return rc;
}

static int copy_entry(const char *src, const char *dst, int recursive, int force) {
    struct stat st;
    if (lstat(src, &st) < 0) {
        fprintf(stderr, "cp: cannot stat '%s': %s\n", src, strerror(errno));
        return 1;
    }

    if (S_ISLNK(st.st_mode)) {
        char target[1024];
        ssize_t n = readlink(src, target, sizeof(target) - 1);
        if (n < 0) {
            fprintf(stderr, "cp: readlink '%s' failed: %s\n", src, strerror(errno));
            return 1;
        }
        target[n] = '\0';
        if (force) {
            unlink(dst);
        }
        if (symlink(target, dst) < 0) {
            fprintf(stderr, "cp: symlink '%s' failed: %s\n", dst, strerror(errno));
            return 1;
        }
        return 0;
    }

    if (S_ISDIR(st.st_mode)) {
        if (!recursive) {
            fprintf(stderr, "cp: omitting directory '%s' (use -r)\n", src);
            return 1;
        }
        if (mkdir(dst, st.st_mode & 0777) < 0 && errno != EEXIST) {
            fprintf(stderr, "cp: cannot create directory '%s': %s\n", dst, strerror(errno));
            return 1;
        }
        DIR *d = opendir(src);
        if (!d) {
            fprintf(stderr, "cp: cannot open directory '%s': %s\n", src, strerror(errno));
            return 1;
        }
        int rc = 0;
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            char s_sub[1024], d_sub[1024];
            snprintf(s_sub, sizeof(s_sub), "%s/%s", src, ent->d_name);
            snprintf(d_sub, sizeof(d_sub), "%s/%s", dst, ent->d_name);
            if (copy_entry(s_sub, d_sub, recursive, force) != 0) {
                rc = 1;
            }
        }
        closedir(d);
        return rc;
    }

    return copy_file_contents(src, dst, st.st_mode, force);
}

int main(int argc, char **argv) {
    int recursive = 0;
    int force = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        for (const char *p = argv[idx] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 'r':
            case 'R':
                recursive = 1;
                break;
            case 'f':
                force = 1;
                break;
            default:
                fprintf(stderr, "cp: unknown option -%c\n", *p);
                return 1;
            }
        }
        idx++;
    }

    if (argc - idx < 2) {
        fprintf(stderr, "Usage: cp [-rf] SRC... DST\n");
        return 1;
    }

    const char *dst = argv[argc - 1];
    struct stat dst_st;
    int dst_is_dir = (stat(dst, &dst_st) == 0 && S_ISDIR(dst_st.st_mode));

    if (argc - idx > 2 && !dst_is_dir) {
        fprintf(stderr, "cp: target '%s' is not a directory\n", dst);
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc - 1; i++) {
        if (dst_is_dir) {
            char target[1024];
            snprintf(target, sizeof(target), "%s/%s", dst, base_name(argv[i]));
            if (copy_entry(argv[i], target, recursive, force) != 0) {
                rc = 1;
            }
        } else {
            if (copy_entry(argv[i], dst, recursive, force) != 0) {
                rc = 1;
            }
        }
    }
    return rc;
}
