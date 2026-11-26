#ifndef FSTAB_H
#define FSTAB_H

#include <stddef.h>

#define FSTAB_MAX_ENTRIES 32

struct fstab_entry {
    char fs_spec[128];
    char mountpoint[256];
    char fstype[64];
    char options[256];
    int dump;
    int pass;
};

/* Parses /etc/fstab-formatted file into entries (up to max_entries).
 * Returns 0 on success, -1 on open failure or syntax error.
 */
int fstab_parse_file(const char *path, struct fstab_entry *entries, size_t max_entries,
                     size_t *out_count);

/* Converts comma-separated mount options into MS_* flags, filesystem data string,
 * and whether 'nofail' was specified.
 */
void fstab_parse_options(const char *opts, unsigned long *flags_out, char *data_out,
                         size_t data_sz, int *nofail_out);

#endif
