#ifndef WINLINUX_COMPOSITOR_XKB_KEYMAP_HPP
#define WINLINUX_COMPOSITOR_XKB_KEYMAP_HPP

#include "keymap.h"

#include <stddef.h>

namespace comp {

/* Generates a valid XKB v1 text keymap from WinLinux's gfx_keymap (.map table) into out_buf.
 * Returns the byte length excluding NUL terminator (0 on truncation or error).
 */
size_t generate_xkb_keymap(const struct gfx_keymap *km, char *out_buf, size_t out_cap);

/* Creates an anonymous memfd holding the NUL-terminated XKB keymap text for wl_keyboard.keymap.
 * Sets *out_size to length including the trailing NUL byte. Returns fd >= 0 or -1 on failure.
 */
int create_xkb_keymap_fd(const struct gfx_keymap *km, uint32_t *out_size);

} // namespace comp

#endif
