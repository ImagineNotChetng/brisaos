#define _GNU_SOURCE

#include "rules.h"

#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int rules_parse_line(const char *line, struct dev_rule *out) {
    char pattern[64], owner[32], mode[16], symlink[64];
    char extra[2];

    const char *p = line;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == '\0' || *p == '\n' || *p == '#') {
        return 0;
    }

    symlink[0] = '\0';
    int n = sscanf(p, "%63s %31s %15s %63s %1s", pattern, owner, mode, symlink, extra);
    if (n < 3 || n > 4) {
        return -1;
    }

    char *end = NULL;
    unsigned long uid = strtoul(owner, &end, 10);
    if (end == owner || *end != ':') {
        return -1;
    }
    const char *gid_str = end + 1;
    unsigned long gid = strtoul(gid_str, &end, 10);
    if (end == gid_str || *end != '\0') {
        return -1;
    }
    unsigned long m = strtoul(mode, &end, 8);
    if (end == mode || *end != '\0' || m > 07777) {
        return -1;
    }
    if (symlink[0] == '/' || strstr(symlink, "..") != NULL) {
        return -1;
    }

    memset(out, 0, sizeof(*out));
    snprintf(out->pattern, sizeof(out->pattern), "%s", pattern);
    out->uid = (uid_t)uid;
    out->gid = (gid_t)gid;
    out->mode = (mode_t)m;
    snprintf(out->symlink, sizeof(out->symlink), "%s", symlink);
    return 1;
}

int rules_load(const char *path, struct dev_rule *rules, size_t max, size_t *count) {
    *count = 0;
    FILE *f = fopen(path, "r");
    if (!f) {
        return -1;
    }

    char line[256];
    while (fgets(line, sizeof(line), f) && *count < max) {
        if (rules_parse_line(line, &rules[*count]) == 1) {
            (*count)++;
        }
    }
    fclose(f);
    return 0;
}

const struct dev_rule *rules_match(const struct dev_rule *rules, size_t count,
                                   const char *devname) {
    for (size_t i = 0; i < count; i++) {
        if (fnmatch(rules[i].pattern, devname, FNM_PATHNAME) == 0) {
            return &rules[i];
        }
    }
    return NULL;
}
