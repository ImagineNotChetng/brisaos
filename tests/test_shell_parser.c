#include "parser.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int tests_run = 0;

#define RUN_TEST(fn)                                                                               \
    do {                                                                                           \
        fn();                                                                                      \
        tests_run++;                                                                               \
        printf("[PASS] %s\n", #fn);                                                                \
    } while (0)

static void test_basic_and_empty(void) {
    struct sh_tokens tok;
    char err[128];

    assert(sh_tokenize("", &tok, err, sizeof(err)) == 0);
    assert(tok.count == 0);
    assert(tok.items == NULL);
    sh_free_tokens(&tok);

    assert(sh_tokenize("   \t\r\n  # full line comment\n", &tok, err, sizeof(err)) == 0);
    assert(tok.count == 0);
    sh_free_tokens(&tok);

    assert(sh_tokenize("  ls   -la   /proc  # trailing comment", &tok, err, sizeof(err)) == 0);
    assert(tok.count == 3);
    assert(strcmp(tok.items[0], "ls") == 0);
    assert(strcmp(tok.items[1], "-la") == 0);
    assert(strcmp(tok.items[2], "/proc") == 0);
    assert(tok.items[3] == NULL);
    sh_free_tokens(&tok);
}

static void test_single_and_double_quotes(void) {
    struct sh_tokens tok;
    char err[128];

    assert(sh_tokenize("echo 'hello   world' \"a 'b' c\"", &tok, err, sizeof(err)) == 0);
    assert(tok.count == 3);
    assert(strcmp(tok.items[0], "echo") == 0);
    assert(strcmp(tok.items[1], "hello   world") == 0);
    assert(strcmp(tok.items[2], "a 'b' c") == 0);
    sh_free_tokens(&tok);

    /* Backslash inside single quotes is literal; inside double quotes escapes " and \. */
    assert(sh_tokenize("echo 'a\\nb\\\\' \"x\\\"y\\\\z\\n\"", &tok, err, sizeof(err)) == 0);
    assert(tok.count == 3);
    assert(strcmp(tok.items[1], "a\\nb\\\\") == 0);
    assert(strcmp(tok.items[2], "x\"y\\z\\n") == 0);
    sh_free_tokens(&tok);

    /* Empty quoted tokens must be preserved, and adjacent segments must concatenate. */
    assert(sh_tokenize("cmd \"\" '' foo\"bar\"'baz'\\ qux", &tok, err, sizeof(err)) == 0);
    assert(tok.count == 4);
    assert(strcmp(tok.items[0], "cmd") == 0);
    assert(strcmp(tok.items[1], "") == 0);
    assert(strcmp(tok.items[2], "") == 0);
    assert(strcmp(tok.items[3], "foobarbaz qux") == 0);
    sh_free_tokens(&tok);
}

static void test_backslash_escapes_and_hash(void) {
    struct sh_tokens tok;
    char err[128];

    assert(sh_tokenize("cat my\\ file\\ name\\#1 foo#bar \\\"quoted\\\"", &tok, err, sizeof(err)) == 0);
    assert(tok.count == 4);
    assert(strcmp(tok.items[0], "cat") == 0);
    assert(strcmp(tok.items[1], "my file name#1") == 0);
    assert(strcmp(tok.items[2], "foo#bar") == 0);
    assert(strcmp(tok.items[3], "\"quoted\"") == 0);
    sh_free_tokens(&tok);
}

static void test_syntax_errors(void) {
    struct sh_tokens tok;
    char err[128];

    assert(sh_tokenize("echo 'unterminated", &tok, err, sizeof(err)) == -1);
    assert(strstr(err, "single quote") != NULL);
    assert(tok.count == 0);
    assert(tok.items == NULL);

    assert(sh_tokenize("echo \"unterminated\\\"", &tok, err, sizeof(err)) == -1);
    assert(strstr(err, "double quote") != NULL);
    assert(tok.count == 0);

    assert(sh_tokenize("echo trailing\\", &tok, err, sizeof(err)) == -1);
    assert(strstr(err, "backslash") != NULL);
    assert(tok.count == 0);
}

static void test_unlimited_arguments(void) {
    const size_t n_args = 500;
    size_t buf_sz = n_args * 12 + 16;
    char *line = malloc(buf_sz);
    assert(line != NULL);

    size_t pos = 0;
    pos += (size_t)snprintf(line + pos, buf_sz - pos, "echo");
    for (size_t i = 0; i < n_args; i++) {
        pos += (size_t)snprintf(line + pos, buf_sz - pos, " \"arg_%zu\"", i);
    }

    struct sh_tokens tok;
    char err[128];
    assert(sh_tokenize(line, &tok, err, sizeof(err)) == 0);
    assert(tok.count == n_args + 1);
    assert(strcmp(tok.items[0], "echo") == 0);
    assert(strcmp(tok.items[1], "arg_0") == 0);
    assert(strcmp(tok.items[n_args], "arg_499") == 0);
    assert(tok.items[n_args + 1] == NULL);

    sh_free_tokens(&tok);
    free(line);
}

static const char *mock_getenv(const char *name) {
    if (strcmp(name, "FOO") == 0) {
        return "bar";
    }
    if (strcmp(name, "EMPTY") == 0) {
        return "";
    }
    return NULL;
}

static void test_variable_expansion(void) {
    struct sh_tokens tok;
    struct sh_expand_ctx ctx = {
        .last_status = 7,
        .expand_vars = 1,
        .getenv_fn = mock_getenv,
    };
    char err[128];

    assert(sh_tokenize_with_ctx(
               "echo $FOO ${FOO}_baz \"$FOO:$?\" '$FOO' \\$FOO $UNDEF $",
               &tok, &ctx, err, sizeof(err)) == 0);
    assert(tok.count == 8);
    assert(strcmp(tok.items[1], "bar") == 0);
    assert(strcmp(tok.items[2], "bar_baz") == 0);
    assert(strcmp(tok.items[3], "bar:7") == 0);
    assert(strcmp(tok.items[4], "$FOO") == 0);
    assert(strcmp(tok.items[5], "$FOO") == 0);
    assert(strcmp(tok.items[6], "") == 0);
    assert(strcmp(tok.items[7], "$") == 0);
    sh_free_tokens(&tok);

    assert(sh_tokenize_with_ctx("echo ${UNCLOSED", &tok, &ctx, err, sizeof(err)) == -1);
    assert(sh_tokenize_with_ctx("echo ${123BAD}", &tok, &ctx, err, sizeof(err)) == -1);
}

int main(void) {
    RUN_TEST(test_basic_and_empty);
    RUN_TEST(test_single_and_double_quotes);
    RUN_TEST(test_backslash_escapes_and_hash);
    RUN_TEST(test_syntax_errors);
    RUN_TEST(test_unlimited_arguments);
    RUN_TEST(test_variable_expansion);

    printf("All %d shell parser unit tests passed.\n", tests_run);
    return 0;
}
