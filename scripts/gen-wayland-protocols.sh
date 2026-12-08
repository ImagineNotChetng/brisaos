#!/usr/bin/env bash
# Generates server/client headers and static protocol tables from wayland-protocols XMLs
# using build/wayland/bin/wayland-scanner without invalidating the build/wayland cache.
set -euo pipefail

PROJECT_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="$PROJECT_ROOT/build"
WL_DIR="$BUILD_DIR/wayland"
PROTO_DIR="$BUILD_DIR/protocols"

bash "$PROJECT_ROOT/scripts/build-wayland.sh"

SCANNER="$WL_DIR/bin/wayland-scanner"
WLP="$WL_DIR/share/wayland-protocols"

PROTOCOLS=(
    "xdg-shell|$WLP/stable/xdg-shell/xdg-shell.xml"
    "xdg-decoration-unstable-v1|$WLP/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml"
    "xdg-output-unstable-v1|$WLP/unstable/xdg-output/xdg-output-unstable-v1.xml"
    "viewporter|$WLP/stable/viewporter/viewporter.xml"
    "fractional-scale-v1|$WLP/staging/fractional-scale/fractional-scale-v1.xml"
    "linux-dmabuf-v1|$WLP/stable/linux-dmabuf/linux-dmabuf-v1.xml"
    "wlr-layer-shell-unstable-v1|$PROJECT_ROOT/protocols/wlr-layer-shell-unstable-v1.xml"
    "ext-foreign-toplevel-list-v1|$WLP/staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml"
    "ext-session-lock-v1|$WLP/staging/ext-session-lock/ext-session-lock-v1.xml"
    "ext-workspace-v1|$WLP/staging/ext-workspace/ext-workspace-v1.xml"
    "winlinux-shell-v1|$PROJECT_ROOT/protocols/winlinux-shell-v1.xml"
)

mkdir -p "$PROTO_DIR"

need_archive=0
objs=()

for entry in "${PROTOCOLS[@]}"; do
    name="${entry%%|*}"
    xml="${entry#*|}"
    shdr="$PROTO_DIR/${name}-server-protocol.h"
    chdr="$PROTO_DIR/${name}-client-protocol.h"
    code="$PROTO_DIR/${name}-protocol.c"
    obj="$PROTO_DIR/${name}-protocol.o"

    if [ ! -f "$shdr" ] || [ "$xml" -nt "$shdr" ]; then
        "$SCANNER" -s server-header "$xml" "$shdr"
    fi
    if [ ! -f "$chdr" ] || [ "$xml" -nt "$chdr" ]; then
        "$SCANNER" -s client-header "$xml" "$chdr"
    fi
    if [ ! -f "$code" ] || [ "$xml" -nt "$code" ]; then
        "$SCANNER" -s public-code "$xml" "$code"
        need_archive=1
    fi
    if [ ! -f "$obj" ] || [ "$code" -nt "$obj" ]; then
        musl-gcc -O2 -std=c99 -ffunction-sections -fdata-sections \
            -isystem "$WL_DIR/include" -c "$code" -o "$obj"
        need_archive=1
    fi
    objs+=("$obj")
done

if [ "$need_archive" -eq 1 ] || [ ! -f "$PROTO_DIR/libwl_protocols.a" ]; then
    rm -f "$PROTO_DIR/libwl_protocols.a"
    ar rcs "$PROTO_DIR/libwl_protocols.a" "${objs[@]}"
fi
