#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? (s + 1) : path;
}

static int copy_and_remove(const char *src, const char *dst) {
    struct stat st;
    if (lstat(src, &st) < 0) {
        fprintf(stderr, "mv: cannot stat '%s': %s\n", src, strerror(errno));
        return 1;
    }

    if (S_ISDIR(st.st_mode)) {
        if (mkdir(dst, st.st_mode & 0777) < 0 && errno != EEXIST) {
            fprintf(stderr, "mv: cannot create directory '%s': %s\n", dst, strerror(errno));
            return 1;
        }
        DIR *d = opendir(src);
        if (!d) {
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
            if (copy_and_remove(s_sub, d_sub) != 0) {
                rc = 1;
            }
        }
        closedir(d);
        if (rc == 0 && rmdir(src) < 0) {
            rc = 1;
        }
        return rc;
    }

    if (S_ISLNK(st.st_mode)) {
        char target[1024];
        ssize_t n = readlink(src, target, sizeof(target) - 1);
        if (n < 0) {
            return 1;
        }
        target[n] = '\0';
        unlink(dst);
        if (symlink(target, dst) < 0) {
            return 1;
        }
        return unlink(src) == 0 ? 0 : 1;
    }

    int in_fd = open(src, O_RDONLY);
    if (in_fd < 0) {
        return 1;
    }
    int out_fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, st.st_mode & 0777);
    if (out_fd < 0) {
        close(in_fd);
        return 1;
    }
    char buf[8192];
    ssize_t n;
    int rc = 0;
    while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
        if (write(out_fd, buf, (size_t)n) != n) {
            rc = 1;
            break;
        }
    }
    if (n < 0) {
        rc = 1;
    }
    close(in_fd);
    if (close(out_fd) < 0) {
        rc = 1;
    }
    if (rc == 0 && unlink(src) < 0) {
        rc = 1;
    }
    return rc;
}

static int move_one(const char *src, const char *dst) {
    if (rename(src, dst) == 0) {
        return 0;
    }
    if (errno == EXDEV) {
        return copy_and_remove(src, dst);
    }
    fprintf(stderr, "mv: cannot move '%s' to '%s': %s\n", src, dst, strerror(errno));
    return 1;
}

int main(int argc, char **argv) {
    int idx = 1;
    while (idx < argc && argv[idx][0] == '-' && argv[idx][1] != '\0') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        }
        if (strcmp(argv[idx], "-f") == 0) {
            idx++;
        } else {
            fprintf(stderr, "mv: unknown option '%s'\n", argv[idx]);
            return 1;
        }
    }

    if (argc - idx < 2) {
        fprintf(stderr, "Usage: mv [-f] SRC... DST\n");
        return 1;
    }

    const char *dst = argv[argc - 1];
    struct stat dst_st;
    int dst_is_dir = (stat(dst, &dst_st) == 0 && S_ISDIR(dst_st.st_mode));

    if (argc - idx > 2 && !dst_is_dir) {
        fprintf(stderr, "mv: target '%s' is not a directory\n", dst);
        return 1;
    }

    int rc = 0;
    for (int i = idx; i < argc - 1; i++) {
        if (dst_is_dir) {
            char target[1024];
            snprintf(target, sizeof(target), "%s/%s", dst, base_name(argv[i]));
            if (move_one(argv[i], target) != 0) {
                rc = 1;
            }
        } else {
            if (move_one(argv[i], dst) != 0) {
                rc = 1;
            }
        }
    }
    return rc;
}
