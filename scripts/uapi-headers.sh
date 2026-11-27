#!/usr/bin/env bash
# Exposes the host's kernel UAPI headers (linux/, asm/, asm-generic/ from linux-libc-dev)
# to musl-gcc without the rest of glibc's /usr/include: creates build/uapi with symlinks.
# Use with: musl-gcc -isystem build/uapi ...
set -e

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
UAPI_DIR="$PROJECT_ROOT/build/uapi"

ASM_DIR="/usr/include/$(gcc -print-multiarch 2>/dev/null)/asm"
[ -d "$ASM_DIR" ] || ASM_DIR="/usr/include/asm"
if [ ! -f /usr/include/linux/netlink.h ] || [ ! -f /usr/include/drm/drm_mode.h ] || [ ! -d "$ASM_DIR" ]; then
    echo "[ERR] Kernel UAPI headers not found (install linux-libc-dev)" >&2
    exit 1
fi

mkdir -p "$UAPI_DIR"
ln -sfn /usr/include/linux "$UAPI_DIR/linux"
ln -sfn "$ASM_DIR" "$UAPI_DIR/asm"
ln -sfn /usr/include/asm-generic "$UAPI_DIR/asm-generic"
ln -sfn /usr/include/drm "$UAPI_DIR/drm"
