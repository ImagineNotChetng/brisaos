#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    int newline = 1;
    int i = 1;

    if (i < argc && strcmp(argv[i], "-n") == 0) {
        newline = 0;
        i++;
    }

    for (; i < argc; i++) {
        if (fputs(argv[i], stdout) == EOF) {
            return 1;
        }
        if (i + 1 < argc) {
            if (putchar(' ') == EOF) {
                return 1;
            }
        }
    }

    if (newline) {
        if (putchar('\n') == EOF) {
            return 1;
        }
    }

    if (fflush(stdout) == EOF) {
        return 1;
    }
    return 0;
}
