#define _POSIX_C_SOURCE 200809L

#include "lineedit.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

static void test_command_completion(void) {
    const char *builtins[] = {"cd", "clear", "echo_builtin_dummy", "env", "exit", "export"};
    struct sh_completions comp;
    size_t wstart = 99;

    assert(sh_complete_word("  ex", 4, builtins, 6, &wstart, &comp) == 0);
    assert(wstart == 2);
    assert(comp.count >= 2);
    assert(comp.lcp_len == 2); /* "ex" common to exit & export */
    int found_exit = 0, found_export = 0;
    for (size_t i = 0; i < comp.count; i++) {
        if (strcmp(comp.items[i], "exit") == 0) {
            found_exit = 1;
        }
        if (strcmp(comp.items[i], "export") == 0) {
            found_export = 1;
        }
    }
    assert(found_exit && found_export);
    sh_free_completions(&comp);

    /* After pipe, command position resumes */
    assert(sh_complete_word("ls | cl", 7, builtins, 6, &wstart, &comp) == 0);
    assert(wstart == 5);
    int found_clear = 0;
    for (size_t i = 0; i < comp.count; i++) {
        if (strcmp(comp.items[i], "clear") == 0) {
            found_clear = 1;
        }
    }
    assert(found_clear);
    sh_free_completions(&comp);
}

static void test_path_completion(void) {
    char tmpdir[] = "/tmp/winlinux_comp_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char f1[512], f2[512], d1[512];
    snprintf(f1, sizeof(f1), "%s/alpha_one.txt", tmpdir);
    snprintf(f2, sizeof(f2), "%s/alpha_two.txt", tmpdir);
    snprintf(d1, sizeof(d1), "%s/sub_dir", tmpdir);

    FILE *f = fopen(f1, "w");
    assert(f != NULL);
    fclose(f);
    f = fopen(f2, "w");
    assert(f != NULL);
    fclose(f);
    assert(mkdir(d1, 0755) == 0);

    const char *builtins[] = {"cat"};
    char line[600];
    snprintf(line, sizeof(line), "cat %s/al", tmpdir);

    struct sh_completions comp;
    size_t wstart = 0;
    assert(sh_complete_word(line, strlen(line), builtins, 1, &wstart, &comp) == 0);
    assert(wstart == 4);
    assert(comp.count == 2);
    assert(comp.lcp_len == strlen(tmpdir) + strlen("/alpha_"));
    sh_free_completions(&comp);

    snprintf(line, sizeof(line), "cat %s/sub", tmpdir);
    assert(sh_complete_word(line, strlen(line), builtins, 1, &wstart, &comp) == 0);
    assert(comp.count == 1);
    assert(comp.items[0][strlen(comp.items[0]) - 1] == '/');
    sh_free_completions(&comp);

    unlink(f1);
    unlink(f2);
    rmdir(d1);
    rmdir(tmpdir);
}

static void test_readline_editing_and_history(void) {
    int in_p[2];
    int out_fd = open("/dev/null", O_WRONLY);
    assert(out_fd >= 0);

    char *hist[] = {"first cmd", "second cmd"};
    const char *builtins[] = {"cat", "clear", "exit"};

    /* Cursor movement: "ab" + Left + "X" + Right + "c" + Enter => "aXbc" */
    assert(pipe(in_p) == 0);
    const char *seq1 = "ab\x1b[DX\x1b[Cc\r";
    assert(write(in_p[1], seq1, strlen(seq1)) == (ssize_t)strlen(seq1));
    close(in_p[1]);
    char *line1 = sh_readline_fd(in_p[0], out_fd, "> ", hist, 2, builtins, 3);
    close(in_p[0]);
    assert(line1 != NULL && strcmp(line1, "aXbc") == 0);
    free(line1);

    /* History Up/Up/Down + Tab completion: Up, Up, Down => "second cmd", then Backspace*3 + "new" */
    assert(pipe(in_p) == 0);
    const char *seq2 = "\x1b[A\x1b[A\x1b[B\x7f\x7f\x7fnew\n";
    assert(write(in_p[1], seq2, strlen(seq2)) == (ssize_t)strlen(seq2));
    close(in_p[1]);
    char *line2 = sh_readline_fd(in_p[0], out_fd, "> ", hist, 2, builtins, 3);
    close(in_p[0]);
    assert(line2 != NULL && strcmp(line2, "second new") == 0);
    free(line2);

    /* UTF-8 input (BUG-007): "añb" + Left + Left + "é" => "aéñb"; Backspace removes the
     * whole two-byte "é"; then Right skips over "ñ" and Delete removes "b". */
    assert(pipe(in_p) == 0);
    const char *seq_utf8 = "a\xc3\xb1" "b\x1b[D\x1b[D\xc3\xa9\r";
    assert(write(in_p[1], seq_utf8, strlen(seq_utf8)) == (ssize_t)strlen(seq_utf8));
    close(in_p[1]);
    char *line_utf8 = sh_readline_fd(in_p[0], out_fd, "> ", hist, 2, builtins, 3);
    close(in_p[0]);
    assert(line_utf8 != NULL && strcmp(line_utf8, "a\xc3\xa9\xc3\xb1" "b") == 0);
    free(line_utf8);

    assert(pipe(in_p) == 0);
    const char *seq_utf8_del = "a\xc3\xa9\xc3\xb1" "b\x1b[D\x1b[D\x7f\x1b[C\x1b[3~\r";
    assert(write(in_p[1], seq_utf8_del, strlen(seq_utf8_del)) == (ssize_t)strlen(seq_utf8_del));
    close(in_p[1]);
    line_utf8 = sh_readline_fd(in_p[0], out_fd, "> ", hist, 2, builtins, 3);
    close(in_p[0]);
    assert(line_utf8 != NULL && strcmp(line_utf8, "a\xc3\xb1") == 0);
    free(line_utf8);

    /* Tab completion of unique builtin: "cl\t\r" => "clear " (with empty PATH) */
    const char *old_path = getenv("PATH");
    char saved_path[4096];
    int had_path = 0;
    if (old_path) {
        snprintf(saved_path, sizeof(saved_path), "%s", old_path);
        had_path = 1;
    }
    setenv("PATH", "/nonexistent_winlinux_test_path", 1);

    assert(pipe(in_p) == 0);
    const char *seq3 = "cl\t\r";
    assert(write(in_p[1], seq3, strlen(seq3)) == (ssize_t)strlen(seq3));
    close(in_p[1]);
    char *line3 = sh_readline_fd(in_p[0], out_fd, "> ", hist, 2, builtins, 3);
    close(in_p[0]);
    assert(line3 != NULL && strcmp(line3, "clear ") == 0);
    free(line3);

    if (had_path) {
        setenv("PATH", saved_path, 1);
    } else {
        unsetenv("PATH");
    }

    close(out_fd);
}

int main(void) {
    RUN_TEST(test_command_completion);
    RUN_TEST(test_path_completion);
    RUN_TEST(test_readline_editing_and_history);

    printf("All %d shell lineedit unit tests passed.\n", tests_run);
    return 0;
}
