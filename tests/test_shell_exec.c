#include "exec.h"
#include "parser.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

static void test_resolve_path(void) {
    char tmpdir[] = "/tmp/winlinux_exec_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char prog_path[512];
    snprintf(prog_path, sizeof(prog_path), "%s/myprog", tmpdir);
    FILE *f = fopen(prog_path, "w");
    assert(f != NULL);
    fputs("#!/bin/sh\n", f);
    fclose(f);
    assert(chmod(prog_path, 0755) == 0);

    char noexec_path[512];
    snprintf(noexec_path, sizeof(noexec_path), "%s/noexec", tmpdir);
    f = fopen(noexec_path, "w");
    assert(f != NULL);
    fclose(f);
    assert(chmod(noexec_path, 0644) == 0);

    char resolved[512];
    int code = 0;
    char path_env[600];
    snprintf(path_env, sizeof(path_env), "/nonexistent_dir_xyz:%s", tmpdir);

    assert(sh_resolve_path("myprog", path_env, resolved, sizeof(resolved), &code) == 0);
    assert(strcmp(resolved, prog_path) == 0);

    assert(sh_resolve_path(prog_path, NULL, resolved, sizeof(resolved), &code) == 0);
    assert(strcmp(resolved, prog_path) == 0);

    assert(sh_resolve_path("missing_cmd_xyz", path_env, resolved, sizeof(resolved), &code) == -1);
    assert(code == 127);

    assert(sh_resolve_path("noexec", path_env, resolved, sizeof(resolved), &code) == -1);
    assert(code == 126);

    assert(sh_resolve_path(tmpdir, path_env, resolved, sizeof(resolved), &code) == -1);
    assert(code == 126);

    unlink(prog_path);
    unlink(noexec_path);
    rmdir(tmpdir);
}

static void test_exec_external_status(void) {
    char *const argv_ok[] = {"true", NULL};
    assert(sh_exec_external(argv_ok) == 0);

    char *const argv_fail[] = {"false", NULL};
    assert(sh_exec_external(argv_fail) == 1);

    char *const argv_missing[] = {"definitely_missing_winlinux_cmd", NULL};
    assert(sh_exec_external(argv_missing) == 127);
}

static void test_last_status_expansion(void) {
    struct sh_tokens tok;
    struct sh_expand_ctx ctx = { .last_status = 42, .expand_vars = 0 };
    char err[128];

    assert(sh_tokenize_with_ctx("echo $? \"$?\" '$?' \"\\$?\"", &tok, &ctx, err, sizeof(err)) == 0);
    assert(tok.count == 5);
    assert(strcmp(tok.items[1], "42") == 0);
    assert(strcmp(tok.items[2], "42") == 0);
    assert(strcmp(tok.items[3], "$?") == 0);
    assert(strcmp(tok.items[4], "$?") == 0);
    sh_free_tokens(&tok);
}

static void test_pipes_and_redirections(void) {
    char tmpdir[] = "/tmp/winlinux_pipe_XXXXXX";
    assert(mkdtemp(tmpdir) != NULL);

    char in_file[512], out_file[512], err_file[512];
    snprintf(in_file, sizeof(in_file), "%s/in.txt", tmpdir);
    snprintf(out_file, sizeof(out_file), "%s/out.txt", tmpdir);
    snprintf(err_file, sizeof(err_file), "%s/err.txt", tmpdir);

    FILE *f = fopen(in_file, "w");
    assert(f != NULL);
    fputs("alpha\nbeta\ngamma\n", f);
    fclose(f);

    char cmdline[1600];
    struct sh_pipeline pl;
    char err[128];

    /* Pipeline: cat < in_file | grep beta > out_file */
    snprintf(cmdline, sizeof(cmdline), "cat < \"%s\" | grep beta > \"%s\"", in_file, out_file);
    assert(sh_parse_pipeline(cmdline, &pl, NULL, err, sizeof(err)) == 0);
    assert(sh_exec_pipeline(&pl, NULL, NULL, NULL) == 0);
    sh_free_pipeline(&pl);

    /* Append >> */
    snprintf(cmdline, sizeof(cmdline), "echo delta >> \"%s\"", out_file);
    assert(sh_parse_pipeline(cmdline, &pl, NULL, err, sizeof(err)) == 0);
    assert(sh_exec_pipeline(&pl, NULL, NULL, NULL) == 0);
    sh_free_pipeline(&pl);

    f = fopen(out_file, "r");
    assert(f != NULL);
    char buf[256] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    assert(n > 0);
    assert(strcmp(buf, "beta\ndelta\n") == 0);

    /* Stderr redirection 2> */
    snprintf(cmdline, sizeof(cmdline), "definitely_missing_winlinux_cmd 2> \"%s\"", err_file);
    assert(sh_parse_pipeline(cmdline, &pl, NULL, err, sizeof(err)) == 0);
    assert(sh_exec_pipeline(&pl, NULL, NULL, NULL) == 127);
    sh_free_pipeline(&pl);

    f = fopen(err_file, "r");
    assert(f != NULL);
    memset(buf, 0, sizeof(buf));
    n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    assert(n > 0);
    assert(strstr(buf, "Command not found") != NULL);

    unlink(in_file);
    unlink(out_file);
    unlink(err_file);
    rmdir(tmpdir);
}

static void test_background_exec(void) {
    struct sh_pipeline pl;
    char err[128];
    assert(sh_parse_pipeline("sleep 0.1", &pl, NULL, err, sizeof(err)) == 0);

    pid_t pgid = 0;
    pid_t last_pid = 0;
    assert(sh_exec_pipeline_ex(&pl, 1, &pgid, &last_pid, NULL, NULL, NULL) == 0);
    assert(pgid > 0);
    assert(last_pid == pgid);

    int status = 0;
    assert(waitpid(last_pid, &status, 0) == last_pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    sh_free_pipeline(&pl);
}

int main(void) {
    RUN_TEST(test_resolve_path);
    RUN_TEST(test_exec_external_status);
    RUN_TEST(test_last_status_expansion);
    RUN_TEST(test_pipes_and_redirections);
    RUN_TEST(test_background_exec);

    printf("All %d shell exec unit tests passed.\n", tests_run);
    return 0;
}
