#ifndef WINLINUX_DEVD_RULES_H
#define WINLINUX_DEVD_RULES_H

#include <stddef.h>
#include <sys/types.h>

#define RULES_MAX 64

/* One /etc/devd.rules line: "<glob> <uid>:<gid> <octal mode> [symlink]". */
struct dev_rule {
    char pattern[64];
    uid_t uid;
    gid_t gid;
    mode_t mode;
    char symlink[64]; /* empty if none; relative to /dev */
};

/* Parses one rules line. Returns 1 for a rule, 0 for a blank/comment line, -1 on syntax error. */
int rules_parse_line(const char *line, struct dev_rule *out);

/* Loads rules from path into rules[]. Returns 0 on success (invalid lines are skipped), -1 if
 * the file cannot be opened.
 */
int rules_load(const char *path, struct dev_rule *rules, size_t max, size_t *count);

/* Returns the first rule whose glob matches devname (relative to /dev), or NULL. */
const struct dev_rule *rules_match(const struct dev_rule *rules, size_t count,
                                   const char *devname);

#endif
