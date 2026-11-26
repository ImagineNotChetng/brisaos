#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: chmod OCTAL_MODE FILE...\n");
        return 1;
    }

    char *end = NULL;
    errno = 0;
    unsigned long mode = strtoul(argv[1], &end, 8);
    if (errno != 0 || end == argv[1] || *end != '\0' || mode > 07777UL) {
        fprintf(stderr, "chmod: invalid mode '%s'\n", argv[1]);
        return 1;
    }

    int rc = 0;
    for (int i = 2; i < argc; i++) {
        if (chmod(argv[i], (mode_t)mode) < 0) {
            fprintf(stderr, "chmod: %s: %s\n", argv[i], strerror(errno));
            rc = 1;
        }
    }
    return rc;
}
