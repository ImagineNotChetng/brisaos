#include <stdio.h>
#include <string.h>
#include <sys/utsname.h>

#define UNAME_S (1U << 0)
#define UNAME_N (1U << 1)
#define UNAME_R (1U << 2)
#define UNAME_V (1U << 3)
#define UNAME_M (1U << 4)

int main(int argc, char **argv) {
    unsigned int mask = 0;

    for (int i = 1; i < argc; i++) {
        if (argv[i][0] != '-' || argv[i][1] == '\0') {
            fprintf(stderr, "Usage: uname [-asnrvm]\n");
            return 1;
        }
        for (const char *p = argv[i] + 1; *p != '\0'; p++) {
            switch (*p) {
            case 'a':
                mask |= UNAME_S | UNAME_N | UNAME_R | UNAME_V | UNAME_M;
                break;
            case 's':
                mask |= UNAME_S;
                break;
            case 'n':
                mask |= UNAME_N;
                break;
            case 'r':
                mask |= UNAME_R;
                break;
            case 'v':
                mask |= UNAME_V;
                break;
            case 'm':
                mask |= UNAME_M;
                break;
            default:
                fprintf(stderr, "uname: unknown option -%c\n", *p);
                return 1;
            }
        }
    }

    if (mask == 0) {
        mask = UNAME_S;
    }

    struct utsname uts;
    if (uname(&uts) < 0) {
        perror("uname");
        return 1;
    }

    int printed = 0;
    const char *fields[] = {uts.sysname, uts.nodename, uts.release, uts.version, uts.machine};
    unsigned int bits[] = {UNAME_S, UNAME_N, UNAME_R, UNAME_V, UNAME_M};

    for (size_t i = 0; i < 5; i++) {
        if (mask & bits[i]) {
            if (printed) {
                putchar(' ');
            }
            fputs(fields[i], stdout);
            printed = 1;
        }
    }
    putchar('\n');
    return 0;
}
