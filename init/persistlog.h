#ifndef PERSISTLOG_H
#define PERSISTLOG_H

#include <stddef.h>

/* Rotates path -> path.1 -> ... -> path.keep_count if path size >= max_bytes.
 * Returns 1 if rotated, 0 if not needed or missing, -1 on error.
 */
int persistlog_rotate(const char *path, size_t max_bytes, int keep_count);

/* Rotates path if needed and opens it for append (0644).
 * Returns open fd >= 0 on success, -1 on failure.
 */
int persistlog_open_append(const char *path, size_t max_bytes, int keep_count);

/* Reads the kernel ring buffer (klogctl) and appends a snapshot to path.
 * Returns 0 on success, -1 on failure.
 */
int persistlog_write_kmsg_snapshot(const char *path, size_t max_bytes, int keep_count);

#endif
